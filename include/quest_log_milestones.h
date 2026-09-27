#ifndef GUARD_QUEST_LOG_MILESTONES_H
#define GUARD_QUEST_LOG_MILESTONES_H

#include "global.h"

void ResetQuestLogMilestones(void);
bool8 IsMilestoneUnlocked(u8 milestoneId);
void UnlockMilestone(u8 milestoneId, const struct QuestLogMilestone *data);
struct QuestLogMilestone *GetMilestone(u8 milestoneId);

struct QuestLogMilestoneDef
{
    u16 mapId;
    const u8 *text;
    u8 type;
    u8 battleTerrain;
};

const struct QuestLogMilestoneDef *GetMilestoneDef(u8 milestoneId);

extern const u8 gText_QuestLogMilestone_PassiveCause[];
extern const u8 gText_QuestLogMilestone_RogueBattle[];
extern const u8 gText_QuestLogMilestone_RogueBattleCatch[];
extern const u8 gText_QuestLogMilestone_CaughtWildMon[];
extern const u8 gText_QuestLogMilestone_DefeatedWildMon[];

// Scratch buffer holding the outcome of whichever real battle ended most recently.
extern struct QuestLogMilestone gLatestBattleMilestoneData;

// Pre-faint HP/cause, read back once battle teardown zeroes the real HP.
void QL_RecordPreFaintHP(u8 battlerId, u16 hpBeforeFaint, bool8 isPassiveDamage);
u16 QL_GetPreFaintHP(u8 side); // side: 0 = player, 1 = opponent
u8 QL_GetPreFaintCauseType(u8 side);

void QL_RecordPreExpGain(u32 expBeforeGain);
u32 QL_GetPreExpGain(void);

#endif // GUARD_QUEST_LOG_MILESTONES_H
