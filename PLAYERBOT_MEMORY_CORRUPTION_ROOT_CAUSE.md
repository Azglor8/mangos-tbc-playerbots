# Playerbot Memory Corruption Root-Cause Analysis and Resolution

## Scope and result

This investigation treated the delayed `ACCESS_VIOLATION` in unrelated code such as `LoadDBC<SpellRadiusEntry>()` as a symptom of earlier undefined behaviour. The Playerbot logout, session-update, AI, context, value-cache, and strategy lifetimes were examined.

Two concrete memory-safety defects were confirmed and fixed:

1. `PlayerbotHolder::UpdateSessions` invalidated its active `std::map` iterator by logging out and erasing the current bot.
2. `PlayerbotAI::UpdateAIInternal` synchronously deleted its own `PlayerbotAI` object, after which its caller continued executing through the deleted object.

Both defects can corrupt allocator or container state and therefore crash later in code that is unrelated to Playerbots. No DBC parsing change is required by these findings.

## Files changed

- `playerbot/PlayerbotMgr.cpp`, current lines 31-63.
- `playerbot/PlayerbotAI.cpp`, current lines 968-975.

No SQL, DBC, spell, strategy, action, trigger, or value implementation was changed.

## Confirmed defect 1: iterator invalidation in UpdateSessions

### Classification

- Primary: iterator invalidation.
- Consequence: undefined behaviour and possible container/heap corruption.
- Confidence that it can explain the delayed crash: High.

### Original failure

The original loop iterated directly over `playerBots`:

```cpp
for (PlayerBotMap::const_iterator itr = GetPlayerBotsBegin(); itr != GetPlayerBotsEnd(); ++itr)
{
    Player* const bot = itr->second;
    // ...
    LogoutPlayerBot(bot->GetObjectGuid().GetRawValue());
}
```

`LogoutPlayerBot` executes `playerBots.erase(guid)`. When `guid` identifies the element referenced by `itr`, that iterator becomes invalid immediately. The loop's `++itr` then operates on an invalid iterator. C++ places no restrictions on the resulting behaviour: it can skip entries, read freed tree nodes, follow corrupt pointers, damage container state, or appear to work until a later allocation exposes the corruption.

Packet and teleport processing introduce a second lifetime hazard inside the same loop. Either operation can execute code that removes the bot. The old code subsequently dereferenced its previously captured `Player*` without proving that the bot still existed.

### Replacement code with every line explained

Current line 31:

```cpp
void PlayerbotHolder::UpdateSessions(uint32 elapsed)
```

This is the existing session-update entry point. Its signature and calling convention were not changed.

Current line 32:

```cpp
{
```

Begins the function scope.

Current line 33:

```cpp
vector<uint32> botGuids;
```

Creates a non-owning snapshot containing only stable bot identifiers. It deliberately does not snapshot `Player*` pointers because logout can delete those objects.

Current line 34:

```cpp
botGuids.reserve(playerBots.size());
```

Reserves enough vector storage for the current map size. This avoids unnecessary vector reallocations while constructing the snapshot; it does not alter `playerBots`.

Current line 35:

```cpp
for (PlayerBotMap::const_iterator itr = GetPlayerBotsBegin(); itr != GetPlayerBotsEnd(); ++itr)
```

Traverses the live map only while building the snapshot. This loop performs no logout and no erasure, so its iterator remains valid for the loop's duration.

Current line 36:

```cpp
    botGuids.push_back(itr->first);
```

Copies the map key, a `uint32` GUID, into the snapshot. A copied integer remains valid even if its corresponding map node and bot are later deleted.

Current line 37 is a blank separator between snapshot construction and processing.

Current line 38:

```cpp
for (vector<uint32>::const_iterator itr = botGuids.begin(); itr != botGuids.end(); ++itr)
```

Iterates the independent GUID vector. Erasing an element from `playerBots` cannot invalidate an iterator into `botGuids`, because they are different containers.

Current line 39:

```cpp
{
```

Begins the per-GUID processing scope.

Current line 40:

```cpp
    Player* bot = GetPlayerBot(*itr);
```

Looks up the current `Player*` from the live map. The pointer is used only until the next operation that may remove the bot.

Current lines 41-42:

```cpp
    if (!bot)
        continue;
```

Handles a bot that was removed after the snapshot was built. No stale pointer is dereferenced; processing advances to the next saved GUID.

Current line 43 is a blank separator.

Current line 44:

```cpp
    if (bot->GetPlayerbotAI() && bot->IsBeingTeleported())
```

Preserves the original teleport condition. It proves that an AI exists before calling its teleport acknowledgement handler.

Current lines 45-47:

```cpp
    {
        bot->GetPlayerbotAI()->HandleTeleportAck();
    }
```

Processes teleport acknowledgement. This call is treated as a possible lifetime boundary because nested processing can remove or log out a bot.

Current line 48:

```cpp
    else if (bot->IsInWorld())
```

Preserves the original rule that normal bot packets are processed only when the bot is in the world and is not taking the teleport branch.

Current lines 49-51:

```cpp
    {
        bot->GetSession()->HandleBotPackets();
    }
```

Processes queued bot packets. Packet handlers can initiate session cleanup or logout, so the captured `bot` pointer must not be trusted after this call.

Current line 52 is a blank separator.

Current line 53:

```cpp
    // Packet and teleport handling can synchronously remove this bot.
```

Documents why another map lookup is mandatory rather than optional defensive coding.

Current line 54:

```cpp
    bot = GetPlayerBot(*itr);
```

Discards the potentially stale pointer value and resolves the GUID against the live ownership map again.

Current lines 55-56:

```cpp
    if (!bot)
        continue;
```

Stops processing if teleport or packet handling removed the bot. This prevents all subsequent dereferences of a deleted `Player`.

Current line 57 is a blank separator.

Current line 58:

```cpp
    if (bot->GetPlayerbotAI() && bot->GetPlayerbotAI()->GetShouldLogOut())
```

Checks that the live bot still has an AI and that the AI has requested deferred logout. The previous `!IsStunnedByLogout()` and `!isLogingOut()` restrictions were removed: the self-delete path sets the deferred flag precisely while one of those states is active, so retaining those restrictions would prevent the deferred request from ever being consumed.

Current lines 59-61:

```cpp
    {
        LogoutPlayerBot(*itr);
    }
```

Performs destructive logout by stable GUID. This may erase `playerBots` and delete `bot` and its AI, but the active iterator belongs to `botGuids`; neither the loop iterator nor any later expression in this iteration dereferences `bot`.

Current lines 62-63:

```cpp
}
}
```

End the vector-processing loop and function. After logout, control reaches these braces without accessing deleted Playerbot objects.

### Removed lines and why

```cpp
Player* const bot = itr->second;
```

Removed because it retained a raw pointer across operations capable of deleting the object. The replacement re-resolves the pointer by GUID.

```cpp
!bot->IsStunnedByLogout() && !bot->GetSession()->isLogingOut()
```

Removed because these checks conflict with deferred forced logout. They would leave `shouldLogOut` set forever when the request originated inside the logout-state branch.

```cpp
LogoutPlayerBot(bot->GetObjectGuid().GetRawValue());
```

Removed because it derives the GUID by dereferencing `bot` immediately before destructive cleanup. The replacement uses the already copied `uint32` GUID.

## Confirmed defect 2: PlayerbotAI deletes itself during UpdateAIInternal

### Classification

- Primary: use-after-free.
- Secondary: dangling `this`, `bot`, context, and Engine pointers on the active call stack.
- Confidence that it can explain the delayed crash: High.

### Original failure sequence

1. The core calls a `PlayerbotAI` update method.
2. That caller invokes `UpdateAIInternal` at `PlayerbotAI.cpp` line 513.
3. `UpdateAIInternal` detects that logout should complete.
4. It directly calls `PlayerbotHolder::LogoutPlayerBot`.
5. `LogoutPlayerBot` erases the holder entry and calls `WorldSession::LogoutPlayer()`.
6. `WorldSession::LogoutPlayer()` deletes the bot's `Player` and `PlayerbotAI`.
7. The nested logout returns to a method whose `this` object no longer exists.
8. `UpdateAIInternal` returns to its caller.
9. The caller continues at lines 515-525 and reads `inCombat`, reads `bot`, calls `HasRealPlayerMaster`, calls `YieldAIInternalThread`, and finishes monitoring through the deleted AI call stack.

Returning immediately after `delete this` does not make the outer call safe. The outer member function still owns an implicit `this` pointer and continues accessing members.

### Replacement code with every line explained

Current line 968:

```cpp
if (logout && !bot->GetSession()->ShouldLogOut(time(nullptr)))
```

Preserves the existing decision condition. The fix changes ownership timing, not the conditions under which forced logout is selected.

Current line 969:

```cpp
{
```

Begins the forced-logout branch.

Current lines 970-972:

```cpp
// LogoutPlayerBot deletes the Player and this PlayerbotAI. Defer the
// actual logout until PlayerbotHolder::UpdateSessions, after this
// update stack has unwound.
```

Records the ownership rule at the point where the previous UAF occurred: destructive logout must not happen from inside the AI object's own update stack.

Current line 973:

```cpp
SetShouldLogOut();
```

Sets the existing `shouldLogOut` flag. This is a state change only; it does not erase the holder map entry and does not delete `Player`, `PlayerbotAI`, `AiObjectContext`, `Engine`, strategies, actions, triggers, or values.

Current line 974:

```cpp
return;
```

Stops this internal update immediately. Control returns while `this` is still alive. The outer AI update can finish safely, after which session processing observes the flag and performs logout.

Current line 975:

```cpp
}
```

Ends the deferred-logout branch.

### Removed lines and why

```cpp
if (master && master->GetPlayerbotMgr())
    master->GetPlayerbotMgr()->LogoutPlayerBot(...);
else
    sRandomPlayerbotMgr.LogoutPlayerBot(...);
```

Both branches synchronously deleted the currently executing AI. They were replaced by a manager-neutral request flag. Both a master's `PlayerbotMgr` and `RandomPlayerbotMgr` inherit the holder session-processing behaviour that consumes the flag.

## Why a later DBC crash is plausible

Neither defect must crash at the point of misuse. Invalid STL iterator operations and use-after-free reads can silently damage or misinterpret memory. The freed allocation can later be reused for a DBC container, spell entry, string, map node, session, or unrelated object. A subsequent lookup such as `LoadDBC<SpellRadiusEntry>()` then becomes the first code to dereference the corrupted state and receive `ACCESS_VIOLATION`.

Therefore the visible crash location identifies where corruption was detected, not necessarily where it originated.

## NamedObjectContext review

`NamedObjectContext<T>` owns raw pointers in `map<string, T*> created`.

- `create()` returns an owned object as a non-owning raw pointer.
- `Erase(name)` deletes that object and erases its map node.
- `Clear()` deletes every created object.
- Context destruction calls `Clear()`.
- `NamedObjectContextList::GetObject()` forwards the same raw pointer to callers.

Potential dangling-pointer paths therefore exist whenever a caller retains the result of `GetValue`, `GetUntypedValue`, `GetAction`, `GetTrigger`, or `GetStrategy` across `Erase`, `Clear`, or AI/context destruction. This is an architectural risk, not a separately proven fault in the audited paths.

`AiObjectContext::ClearValues` and `ClearExpiredValues` first snapshot value names, look up each value for the expiration test, then erase it. The reviewed callers do not retain the erased pointer afterward. No change was made because changing cache ownership without a demonstrated path would be broader and riskier than the confirmed fixes.

## Engine strategy lifetime review

The `Engine` strategy map contains non-owning `Strategy*` values supplied by `AiObjectContext`.

- `Engine::Reset()` deletes queued `ActionNode` wrappers, `TriggerNode` wrappers, and multiplier objects, then clears their containers.
- `Engine::Init()` calls `Reset()` before rebuilding trigger, multiplier, and default-action tables from active strategies.
- `removeStrategy()` removes the non-owning strategy pointer and invokes `Init()` when requested.
- `removeAllStrategies()` clears the map and immediately calls `Init()`, which clears all dependent tables.
- `Engine::~Engine()` calls `Reset()` before clearing its strategy map.

This ordering does not reveal a confirmed strategy UAF: dependent runtime tables are destroyed before context-owned strategies are destroyed. No Engine change was justified.

## AI cache risk review

The cache API returns raw, non-owning objects:

- `GetValue()` and `GetUntypedValue()` can return objects later deleted by `ClearValues`, `ClearExpiredValues`, `Erase`, or context destruction.
- `GetAction()` and `GetTrigger()` return objects deleted by their owning context during AI destruction.
- `GetStrategy()` returns a context-owned strategy pointer used non-owningly by Engine.

The complete invalidation rule is: none of these pointers may survive a matching cache erase, cache clear, AI reset that clears the owning context, or PlayerbotAI destruction. The audited clearing callers use retrieved values locally and do not retain them beyond the clear operation.

`SharedObjectContext::GetUntypedValue()` creates a temporary `PlayerbotAI`, constructs or retrieves a shared value, and deletes the temporary AI. A shared value that later dereferences its inherited AI pointer could therefore be unsafe. No proven dereference was identified during this investigation, so this remains a documented Medium/Low-confidence risk rather than an unverified code change.

## Behavioural side effects

- Destructive logout occurs slightly later: during holder session processing instead of recursively inside the AI update.
- A bot removed during packet or teleport handling is skipped safely.
- A GUID present in the snapshot but removed before its turn is ignored.
- A bot added after snapshot construction is processed on the next update, not the current one.
- Requested logout is honored even when the session is already marked as logging out or the player is stunned by logout.
- No gameplay AI, strategy selection, cache expiration interval, or bot command semantics are intentionally changed.

## Verification and resolution procedure

1. Regenerate the TBC build directory. The existing cache references `D:\Games\mangosmaster\mangos-tbc-master` and a missing Visual Studio 18 instance, so it cannot validate this checkout.
2. Configure with Playerbots enabled and point the build at this Playerbot source tree as appropriate for the local CMake setup.
3. Build a debug or RelWithDebInfo server with iterator debugging or AddressSanitizer where supported.
4. Exercise master-owned and random-bot logins and logouts repeatedly.
5. Trigger logout while bots are teleporting, processing packets, resting, taxi flying, grouped, and during master-session shutdown.
6. Confirm multiple bots can request logout in one session update without skipped entries or invalid-iterator assertions.
7. Confirm the AI update returns normally after setting `shouldLogOut` and that deletion occurs later from `UpdateSessions`.
8. Run a prolonged bot churn test while loading maps and DBC-dependent spell data.
9. Inspect dumps for the original invalid `Player`, `PlayerbotAI`, map-node, and context pointer patterns.

`git diff --check` passes for the implemented patch. Full compilation remains blocked until the stale CMake cache is regenerated.

## Final confidence assessment

| Finding | Classification | Fixed | Crash confidence |
|---|---|---:|---|
| Erase current `playerBots` entry during direct iteration | Iterator invalidation / container corruption | Yes | High |
| Logout deletes executing `PlayerbotAI`, caller continues using it | Use-after-free / dangling pointer | Yes | High |
| Cache pointers retained across `Erase` or `Clear` | Architectural dangling-pointer risk | No confirmed path | Medium/Low |
| Shared values constructed with temporary AI pointer | Potential dangling pointer | No confirmed dereference | Medium/Low |
| Engine tables retaining destroyed strategies | Not found in audited ordering | No change required | Low |
| Double deletion | Not found | No change required | Low |
| Cross-thread race causing this corruption | Not confirmed | No change required | Low |
