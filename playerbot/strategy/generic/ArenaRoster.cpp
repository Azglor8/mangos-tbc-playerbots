#include "playerbot/playerbot.h"
#include "ArenaRoster.h"
#include "ArenaBrain.h"
#include "playerbot/PlayerbotFactory.h"
#include "playerbot/AiFactory.h"
#include "playerbot/Talentspec.h"
#include "playerbot/RandomPlayerbotMgr.h"
#include "Chat/Chat.h"
#include "Groups/Group.h"
#ifdef CMANGOS
#include "Arena/ArenaTeam.h"
#endif
#ifdef MANGOS
#include "ArenaTeam.h"
#endif
#include <algorithm>
#include <memory>
#include <set>
#include <sstream>

using namespace ai;
namespace AP = ai::ArenaPolicy;

// TBC port of the partner half of AzerothCore mod-arena-roster (ArenaRosterCommand.cpp).
// Differences from the original, all forced by CMaNGOS PlayerBots:
//  - no addclass pool / pinned partner table: the bots in your party ARE the roster;
//  - gear comes from PlayerbotFactory::InitArenaEquipment (TBC S1/honor tiers by rating)
//    instead of WotLK season sets matched to item level;
//  - your own (non-random-bot) characters only get talents, never a gear wipe.
namespace
{
    char const* const ROSTER_TAB_KEY = "arenaRosterTab";   // chosen tree + 1, per bot guid

    char const* TabName(uint8 cls, int tab)
    {
        static char const* const names[12][3] =
        {
            {"?", "?", "?"}, {"Arms", "Fury", "Protection"}, {"Holy", "Protection", "Retribution"},
            {"Beast Mastery", "Marksmanship", "Survival"}, {"Assassination", "Combat", "Subtlety"},
            {"Discipline", "Holy", "Shadow"}, {"?", "?", "?"}, {"Elemental", "Enhancement", "Restoration"},
            {"Arcane", "Fire", "Frost"}, {"Affliction", "Demonology", "Destruction"}, {"?", "?", "?"},
            {"Balance", "Feral", "Restoration"},
        };
        return cls < 12 && tab >= 0 && tab < 3 ? names[cls][tab] : "?";
    }

    ArenaType ParseBracket(std::string s)
    {
        s = AP::Lower(AP::Trim(s));
        if (s == "2v2" || s == "2") return ARENA_TYPE_2v2;
        if (s == "3v3" || s == "3") return ARENA_TYPE_3v3;
        if (s == "5v5" || s == "5") return ARENA_TYPE_5v5;
        return ArenaType(0);
    }

    std::vector<Player*> PartyBots(Player* owner)
    {
        std::vector<Player*> out;
        Group* group = owner->GetGroup();
        if (!group) return out;
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->getSource();
            PlayerbotAI* ai = member ? member->GetPlayerbotAI() : nullptr;
            if (member && member != owner && member->IsInWorld() && ai && !ai->IsRealPlayer())
                out.push_back(member);
        }
        return out;
    }

    std::string TemplateLink(uint8 cls, int tab)
    {
        for (AP::TemplateSpec const& t : sPlayerbotAIConfig.arenaTemplate.templates)
            for (AP::SlotSpec const& s : t.slots)
                if (s.cls == cls && s.tab == tab && !s.talents.empty()) return s.talents;
        return "";
    }

    int PremadePathForTab(uint8 cls, int tab)
    {
        if (cls >= MAX_CLASSES) return -1;
        for (TalentPath& path : sPlayerbotAIConfig.classSpecs[cls].talentPath)
            if (!path.talentSpec.empty() && path.talentSpec.back().highestTree() == tab)
                return path.id;
        return -1;
    }

    int DesiredTab(Player* bot)
    {
        uint32 const stored = sRandomPlayerbotMgr.GetValue(bot->GetGUIDLow(), ROSTER_TAB_KEY);
        if (stored >= 1 && stored <= 3) return int(stored) - 1;
        if (bot->getClass() == CLASS_WARLOCK) return 1;
        return AiFactory::GetPlayerSpecTab(bot);
    }

    // Arena talents for `tab`: the arena template build for that class/tree when one exists,
    // else a premade spec in that tree. Returns a short description for the chat reply.
    // aiOverride: temporary AI for a real player's own character (it has no PlayerbotAI of its own).
    std::string ApplySpec(Player* bot, int tab, PlayerbotAI* aiOverride = nullptr)
    {
        // PlayerbotAI* ai = bot->GetPlayerbotAI();
        PlayerbotAI* ai = aiOverride ? aiOverride : bot->GetPlayerbotAI();
        uint8 const cls = bot->getClass();
        std::string const link = TemplateLink(cls, tab);
        bool applied = false;
        bot->resetTalents(true);
        if (!link.empty())
        {
            std::ostringstream out;
            TalentSpec base(bot);
            if (base.CheckTalentLink(link, &out))
            {
                TalentSpec spec(bot, link);
                if (bot->GetLevel() < DEFAULT_MAX_LEVEL)
                    spec.CropTalents(bot);
                if (spec.CheckTalents(bot, &out))
                {
                    spec.ApplyTalents(bot, &out);
                    sRandomPlayerbotMgr.SetValue(bot->GetGUIDLow(), "specNo", 0);
                    sRandomPlayerbotMgr.SetValue(bot->GetGUIDLow(), "specLink", 1, TalentSpec(bot).GetTalentLink());
                    applied = true;
                }
            }
        }
        if (!applied)
        {
            int const path = PremadePathForTab(cls, tab);
            sRandomPlayerbotMgr.SetValue(bot->GetGUIDLow(), "specNo", path >= 0 ? uint32(path + 1) : 0);
            sRandomPlayerbotMgr.SetValue(bot->GetGUIDLow(), "specLink", 0);
            if (sRandomPlayerbotMgr.IsRandomBot(bot))
                ai->DoSpecificAction("auto talents", Event("arena roster"), true);
            else if (path >= 0)
            {
                // Only explicit .arenaroster spec reaches this branch for
                // account characters. Automatic talent assignment is disabled.
                for (TalentPath const& candidate : sPlayerbotAIConfig.classSpecs[cls].talentPath)
                {
                    if (candidate.id != path || candidate.talentSpec.empty())
                        continue;
                    TalentSpec spec = candidate.talentSpec.back();
                    spec.CropTalents(bot);
                    std::ostringstream out;
                    if (spec.CheckTalents(bot, &out))
                        spec.ApplyTalents(bot, &out);
                    break;
                }
            }
        }
        ai->DoSpecificAction("auto learn spell", Event("arena roster"), true);
        ai->UpdateTalentSpec();
        if (!aiOverride)
            ai->ResetStrategies();
        std::ostringstream note;
        int const now = AiFactory::GetPlayerSpecTab(bot);
        note << TabName(cls, now) << (applied ? " (arena template build)" : " (premade build)");
        if (now != tab) note << " - wanted " << TabName(cls, tab) << ", check the premade specs for this class";
        return note.str();
    }

    uint32 TeamRatingFor(Player* owner, Player* bot)
    {
        uint32 rating = 0;
        for (uint8 slot = 0; slot < MAX_ARENA_SLOT; ++slot)
            if (ArenaTeam* team = sObjectMgr.GetArenaTeamById(owner->GetArenaTeamId(slot)))
                if (team->HaveMember(bot->GetObjectGuid())) rating = std::max(rating, team->GetRating());
        return rating ? rating : 1500;
    }

    // SetSentErrorMessage is protected in this core: show the reason and report the command
    // as handled so the core does not append its generic syntax help.
    bool Fail(ChatHandler* handler, char const* text)
    {
        handler->SendSysMessage(text);
        return true;
    }

    void Usage(ChatHandler* handler)
    {
        handler->SendSysMessage(".arenaroster go <2v2|3v3|5v5>        - make/fill your arena team with the bots in your party");
        handler->SendSysMessage(".arenaroster sync [rating]           - level 70, arena talents and PvP gear for you and your party bots");
        handler->SendSysMessage(".arenaroster spec [<target>] <spec>  - set PvP tree (disc, resto, arms) for targeted/named bot or yourself");
        handler->SendSysMessage(".arenaroster status                  - your arena teams and party bots");
    }

    bool HandleStatus(ChatHandler* handler, Player* owner)
    {
        for (uint8 slot = 0; slot < MAX_ARENA_SLOT; ++slot)
        {
            ArenaTeam* team = sObjectMgr.GetArenaTeamById(owner->GetArenaTeamId(slot));
            if (!team) continue;
            std::ostringstream line;
            line << uint32(team->GetType()) << "v" << uint32(team->GetType()) << ": " << team->GetName() << " (rating "
                 << team->GetRating() << (team->GetCaptainGuid() == owner->GetObjectGuid() ? ", you are captain" : "") << "):";
            for (ArenaTeamMember const& m : team->GetMembers())
                line << " " << m.name << (sObjectMgr.GetPlayer(m.guid) ? "" : "(offline)");
            handler->SendSysMessage(line.str().c_str());
        }
        std::vector<Player*> bots = PartyBots(owner);
        if (bots.empty()) handler->SendSysMessage("No bots in your party.");
        for (Player* bot : bots)
            handler->PSendSysMessage("Party bot %s: level %u, %s (talents %s)", bot->GetName(), bot->GetLevel(),
                TabName(bot->getClass(), AiFactory::GetPlayerSpecTab(bot)), TalentSpec(bot).GetTalentLink().c_str());
        return true;
    }

    bool HandleGo(ChatHandler* handler, Player* owner, std::string const& bracket)
    {
        ArenaType const type = ParseBracket(bracket);
        if (!type) return Fail(handler, "Usage: .arenaroster go <2v2|3v3|5v5>");
        if (owner->InBattleGroundQueue() || owner->InBattleGround())
            return Fail(handler, "Leave the battleground/arena queue first.");
        uint8 const slot = ArenaTeam::GetSlotByType(type);
        ArenaTeam* team = sObjectMgr.GetArenaTeamById(owner->GetArenaTeamId(slot));
        if (team && team->GetCaptainGuid() != owner->GetObjectGuid())
        {
            handler->PSendSysMessage("You are in %s but not its captain; only the captain can set the roster.", team->GetName().c_str());
            return true;
        }
        // Existing team members always stay. Only party bots that are not on the team yet are added.
        std::vector<Player*> bots;
        for (Player* bot : PartyBots(owner))
            if (!team || !team->HaveMember(bot->GetObjectGuid()))
                bots.push_back(bot);
        size_t const existing = team ? team->GetMembersSize() : 1;
        if (existing + bots.size() != size_t(type))
        {
            handler->PSendSysMessage("A %uv%u team needs %u member(s); %s has %u and your party has %u more bot(s) to add.",
                uint32(type), uint32(type), uint32(type), team ? team->GetName().c_str() : "your new team",
                uint32(existing), uint32(bots.size()));
            return true;
        }
        if (owner->GetLevel() < DEFAULT_MAX_LEVEL) return Fail(handler, "You must be level 70 for rated arena.");
        for (Player* bot : bots)
        {
            if (bot->GetLevel() < DEFAULT_MAX_LEVEL)
            {
                handler->PSendSysMessage("%s is level %u: run .arenaroster sync first.", bot->GetName(), bot->GetLevel());
                return true;
            }
            if (bot->InBattleGroundQueue() || bot->InBattleGround())
            {
                handler->PSendSysMessage("%s is in a battleground or queue.", bot->GetName());
                return true;
            }
        }

        if (!team)
        {
            std::string base = std::string(owner->GetName()) + " " + std::to_string(uint32(type)) + "v" + std::to_string(uint32(type));
            std::string name = base;
            for (int i = 2; sObjectMgr.GetArenaTeamByName(name) && i < 100; ++i) name = base + " " + std::to_string(i);
            team = new ArenaTeam();
            if (!team->Create(owner->GetObjectGuid(), type, name))
            {
                delete team;
                return Fail(handler, "Could not create the arena team.");
            }
            team->SetEmblem(urand(0xFF000000, 0xFFFFFFFF), urand(0, 101), urand(0xFF000000, 0xFFFFFFFF), urand(0, 5), urand(0xFF000000, 0xFFFFFFFF));
            sObjectMgr.AddArenaTeam(team);
            handler->PSendSysMessage("Created arena team %s.", team->GetName().c_str());
        }

        // Existing members of this team are never removed; only the new bots are added. A new bot
        // is taken out of its other team of this bracket first, and that team keeps its remaining
        // members (captaincy passes on if the bot captained it).
        for (Player* bot : bots)
        {
            if (ArenaTeam* other = sObjectMgr.GetArenaTeamById(bot->GetArenaTeamId(slot)))
            {
                if (other->GetCaptainGuid() == bot->GetObjectGuid())
                {
                    if (other->GetMembersSize() > 1)
                    {
                        for (ArenaTeamMember const& m : other->GetMembers())
                            if (m.guid != bot->GetObjectGuid())
                            {
                                other->SetCaptain(m.guid);
                                break;
                            }
                        other->DelMember(bot->GetObjectGuid());
                        other->SaveToDB();
                    }
                    else
                    {
                        other->Disband(nullptr);
                        delete other;
                    }
                }
                else
                    other->DelMember(bot->GetObjectGuid());
            }
            if (!team->AddMember(bot->GetObjectGuid()))
            {
                handler->PSendSysMessage("Could not add %s to %s (team full?). Use .arenaroster status.", bot->GetName(), team->GetName().c_str());
                return true;
            }
            team->BroadcastEvent(ERR_ARENA_TEAM_JOIN_SS, bot->GetObjectGuid(), bot->GetName(), team->GetName().c_str());
        }
        team->SaveToDB();
        team->Query(owner->GetSession());
        team->Stats(owner->GetSession());
        team->Roster(owner->GetSession());

        std::ostringstream line;
        line << team->GetName() << " (" << uint32(type) << "v" << uint32(type) << ", rating " << team->GetRating() << ") is ready:";
        for (ArenaTeamMember const& m : team->GetMembers()) line << " " << m.name;
        line << ". Queue rated at an arena battlemaster as a group.";
        handler->SendSysMessage(line.str().c_str());
        ArenaBrain::LogLine("event=roster | action=go | player=" + std::string(owner->GetName()) + " | team=" + team->GetName() +
            " | bracket=" + std::to_string(uint32(type)) + " | members=" + std::to_string(team->GetMembersSize()));
        return true;
    }

    bool HandleSync(ChatHandler* handler, Player* owner, std::string const& ratingArg)
    {
        // std::vector<Player*> bots = PartyBots(owner);
        // if (bots.empty()) return Fail(handler, "No bots in your party.");
        std::vector<Player*> bots = PartyBots(owner);
        // Your own real character is synced too (PvP gear), through a temporary AI.
        bots.insert(bots.begin(), owner);
        uint32 const forced = ratingArg.empty() ? 0 : uint32(std::max(0, atoi(ratingArg.c_str())));
        uint32 const ownerAccount = owner->GetSession()->GetAccountId();
        for (Player* bot : bots)
        {
            bool const self = bot == owner && !owner->GetPlayerbotAI();
            std::unique_ptr<PlayerbotAI> tempAi;
            if (self)
                tempAi.reset(new PlayerbotAI(owner));
            PlayerbotAI* aiPtr = tempAi.get();
            if (bot->InBattleGround() || bot->InBattleGroundQueue() || bot->IsInCombat())
            {
                handler->PSendSysMessage("%s: skipped (in combat, a battleground or a queue).", bot->GetName());
                continue;
            }
            bool const randomBot = sRandomPlayerbotMgr.IsRandomBot(bot);
            // Gear is rebuilt for random bots and for characters on the owner's account.
            bool const gearable = randomBot || self || bot->GetSession()->GetAccountId() == ownerAccount;
            int const tab = DesiredTab(bot);
            std::ostringstream note;
            note << bot->GetName() << ": ";
            if (bot->GetLevel() < DEFAULT_MAX_LEVEL)
            {
                if (!randomBot)
                {
                    handler->PSendSysMessage("%s is your own character below 70: level it normally.", bot->GetName());
                    continue;
                }
                PlayerbotFactory factory(bot, DEFAULT_MAX_LEVEL);
                factory.Randomize(false, false);
                sRandomPlayerbotMgr.SetValue(bot, "level", DEFAULT_MAX_LEVEL);
                note << "level 70, ";
            }
            // Previous: note << ApplySpec(bot, tab, aiPtr);
            // Sync is preparation, not permission to respec a player's character.
            // Explicit .arenaroster spec still applies a requested build.
            if (randomBot)
                note << ApplySpec(bot, tab, aiPtr);
            else
                note << TabName(bot->getClass(), AiFactory::GetPlayerSpecTab(bot)) << " (talents unchanged)";
            // if (randomBot)
            if (gearable)
            {
                uint32 const rating = forced ? forced : TeamRatingFor(owner, bot);
                PlayerbotFactory factory(bot, bot->GetLevel(), 0, aiPtr);
                factory.InitArenaEquipment(rating);
                note << ", PvP gear for rating " << rating;
            }
            else
                note << ", gear unchanged (your own character)";
            bot->SetHealthPercent(100);
            if (bot->GetMaxPower(POWER_MANA) > 0) bot->SetPower(POWER_MANA, bot->GetMaxPower(POWER_MANA));
            handler->SendSysMessage(note.str().c_str());
            ArenaBrain::LogLine("event=roster | action=sync | player=" + std::string(owner->GetName()) + " | " + note.str());
        }
        return true;
    }

    bool HandleSpec(ChatHandler* handler, Player* owner, std::vector<std::string> const& tokens)
    {
        if (tokens.empty()) return Fail(handler, "Usage: .arenaroster spec [<botname>] <spec>");

        Player* target = nullptr;
        std::string specArg;

        if (tokens.size() == 1)
        {
            specArg = tokens[0];
            ObjectGuid const selGuid = owner->GetSelectionGuid();
            Player* sel = selGuid ? sObjectMgr.GetPlayer(selGuid) : nullptr;
            target = sel ? sel : owner;
        }
        else
        {
            std::string const& first = tokens[0];
            if (AP::Lower(owner->GetName()) == AP::Lower(first))
            {
                target = owner;
                for (size_t i = 1; i < tokens.size(); ++i)
                {
                    if (!specArg.empty()) specArg += " ";
                    specArg += tokens[i];
                }
            }
            else
            {
                for (Player* b : PartyBots(owner))
                {
                    if (AP::Lower(b->GetName()) == AP::Lower(first))
                    {
                        target = b;
                        break;
                    }
                }
                if (target)
                {
                    for (size_t i = 1; i < tokens.size(); ++i)
                    {
                        if (!specArg.empty()) specArg += " ";
                        specArg += tokens[i];
                    }
                }
                else
                {
                    ObjectGuid const selGuid = owner->GetSelectionGuid();
                    Player* sel = selGuid ? sObjectMgr.GetPlayer(selGuid) : nullptr;
                    target = sel ? sel : owner;
                    for (size_t i = 0; i < tokens.size(); ++i)
                    {
                        if (!specArg.empty()) specArg += " ";
                        specArg += tokens[i];
                    }
                }
            }
        }

        bool const isOwner = (target == owner);
        if (!isOwner)
        {
            bool inParty = false;
            for (Player* b : PartyBots(owner))
            {
                if (b == target)
                {
                    inParty = true;
                    break;
                }
            }
            if (!inParty) return Fail(handler, "Target must be yourself or a bot in your party.");
        }

        int const tab = AP::ParseSpec(target->getClass(), specArg);
        if (tab < 0)
        {
            uint8 const cls = target->getClass();
            handler->PSendSysMessage("Unknown spec. %s trees: %s, %s, %s (or 0, 1, 2).", target->GetName(),
                TabName(cls, 0), TabName(cls, 1), TabName(cls, 2));
            return true;
        }

        if (target->InBattleGround() || target->IsInCombat())
            return Fail(handler, "Not while the target is fighting or in a battleground.");

        sRandomPlayerbotMgr.SetValue(target->GetGUIDLow(), ROSTER_TAB_KEY, uint32(tab + 1));

        std::unique_ptr<PlayerbotAI> tempAi;
        if (isOwner && !owner->GetPlayerbotAI())
            tempAi.reset(new PlayerbotAI(owner));
        PlayerbotAI* aiPtr = tempAi.get();

        std::string const note = ApplySpec(target, tab, aiPtr);
        handler->PSendSysMessage("%s: %s. Run .arenaroster sync for matching PvP gear.", target->GetName(), note.c_str());
        return true;
    }
}

bool ArenaRoster::HandleCommand(ChatHandler* handler, char* args)
{
    WorldSession* session = handler->GetSession();
    Player* owner = session ? session->GetPlayer() : nullptr;
    if (!owner) return Fail(handler, "Use this command in game.");
    std::istringstream in(args ? args : "");
    std::string sub, a1, a2;
    in >> sub >> a1 >> a2;
    sub = AP::Lower(sub);
    if (sub == "status") return HandleStatus(handler, owner);
    if (sub == "go") return HandleGo(handler, owner, a1);
    if (sub == "sync") return HandleSync(handler, owner, a1);
    if (sub == "spec")
    {
        std::vector<std::string> tokens;
        if (!a1.empty()) tokens.push_back(a1);
        if (!a2.empty()) tokens.push_back(a2);
        std::string extra;
        while (in >> extra) tokens.push_back(extra);
        return HandleSpec(handler, owner, tokens);
    }
    Usage(handler);
    return true;
}
