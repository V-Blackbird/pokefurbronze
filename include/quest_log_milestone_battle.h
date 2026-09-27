#ifndef GUARD_QUEST_LOG_MILESTONE_BATTLE_H
#define GUARD_QUEST_LOG_MILESTONE_BATTLE_H

#include "global.h"

// Reads the milestone ID from VAR_0x8004, commits the latest battle's captured data into that
// milestone's save slot on first call, then renders a "fake battle" recreation of it (target
// Pokémon sprite + HP bar + player trainer sprite + ball-throw/catch + flavor text) as a
// full-screen scene, returning control to the calling script when the player dismisses it.
void TriggerQuestLogMilestone(void);

// Launches an already-unlocked milestone as one step in an ongoing Continue recap. Called from
// quest_log.c's merged playback order, not the VAR_0x8004/special convention TriggerQuestLogMilestone
// uses (script-only) — always a pure re-render, and advances the recap's own playhead on
// completion instead of returning to a map script.
void LaunchQuestLogMilestoneForPlayback(u8 milestoneId, u8 remainingCount);

// Same idea as LaunchQuestLogMilestoneForPlayback, but for a battle-type normal quest log scene
// (QL_START_BATTLE_SNAPSHOT, currently wild-encounter scenes only) instead of a fixed milestone
// slot — sceneIndex is a real index into gSaveBlock1Ptr->questLog[], resolved via
// QL_GetSceneBattleSnapshot (quest_log.c) rather than GetMilestone. Called from quest_log.c's
// merged playback order (QLPlayback_GotoCurrentEntry).
void LaunchQuestLogBattleSceneForPlayback(u8 sceneIndex, u8 remainingCount);

// Test scaffolding only: seeds a plausible starter-catch milestone and shows it immediately.
void DebugSeedAndShowTestMilestone(void);

// Test scaffolding only: seeds a plausible MILESTONE_TYPE_BATTLE record and shows it immediately.
void DebugSeedAndShowTestBattleMilestone(void);

// Test scaffolding only: same as above, but seeds the wasCaught ending instead of the faint one.
void DebugSeedAndShowTestBattleCatchMilestone(void);

#endif // GUARD_QUEST_LOG_MILESTONE_BATTLE_H
