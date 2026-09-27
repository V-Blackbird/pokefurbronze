const u8 gText_QuestLogMilestone_StarterCatch[] = _("Caught {STR_VAR_1} at the start\nof the journey!");
// STR_VAR_1 is the trainer's name here, not the player's.
const u8 gText_QuestLogMilestone_ImportantBattle[] = _("Managed to defeat TRAINER {STR_VAR_1}'s last\nPOKéMON {STR_VAR_2} with {STR_VAR_3}!");
// Filler for STR_VAR_3 when the finishing blow was passive/status, not a move.
const u8 gText_QuestLogMilestone_PassiveCause[] = _("status damage");

const u8 gText_QuestLogMilestone_RogueBattle[] = _("Managed to defeat {STR_VAR_2}\nthat had gone rogue!");
// Shared by every MILESTONE_TYPE_BATTLE catch ending -- only a rogue-mon battle can end in a catch.
const u8 gText_QuestLogMilestone_RogueBattleCatch[] = _("After a tough battle {STR_VAR_1} caught\n{STR_VAR_2} that had gone rogue!");

// Used for scene-sourced wild encounters instead of the curated milestone text above.
const u8 gText_QuestLogMilestone_CaughtWildMon[] = _("{STR_VAR_1} managed to catch the POKéMON\n{STR_VAR_2} in {STR_VAR_3}.");
const u8 gText_QuestLogMilestone_DefeatedWildMon[] = _("{STR_VAR_1} managed to defeat the POKéMON\n{STR_VAR_2} in {STR_VAR_3}.");
