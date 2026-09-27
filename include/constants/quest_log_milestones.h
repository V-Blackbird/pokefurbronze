#ifndef GUARD_CONSTANTS_QUEST_LOG_MILESTONES_H
#define GUARD_CONSTANTS_QUEST_LOG_MILESTONES_H

#define NUM_QUEST_LOG_MILESTONES 8

#define MILESTONE_TYPE_STATIC        0
#define MILESTONE_TYPE_STARTER_CATCH 1
#define MILESTONE_TYPE_BATTLE        2

#define MILESTONE_CAUSE_MOVE    0
#define MILESTONE_CAUSE_PASSIVE 1

// Milestone IDs. Index into gSaveBlock1Ptr->questLogMilestones[].
// Filled in as story content is written.
#define MILESTONE_STARTER_CATCH    0
// Placeholder slot for the first two-sided MILESTONE_TYPE_BATTLE recreation.
#define MILESTONE_IMPORTANT_BATTLE 1
// Evanlyn's own curated milestone slot, separate from MILESTONE_IMPORTANT_BATTLE.
#define MILESTONE_EVANLYN_BATTLE 2

#endif // GUARD_CONSTANTS_QUEST_LOG_MILESTONES_H
