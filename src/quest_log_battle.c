#include "global.h"
#include "gflib.h"
#include "battle.h"
#include "battle_anim.h"
#include "link.h"
#include "overworld.h"
#include "quest_log.h"
#include "quest_log_milestones.h"
#include "constants/trainers.h"
#include "constants/opponents.h"
#include "constants/moves.h"

static void GetLinkMultiBattlePlayerIndexes(s32 *, s32 *);

void TrySetQuestLogBattleEvent(void)
{
    if (!(gBattleTypeFlags & (BATTLE_TYPE_LINK | BATTLE_TYPE_OLD_MAN_TUTORIAL | BATTLE_TYPE_POKEDUDE)) && (gBattleOutcome == B_OUTCOME_WON || gBattleOutcome == B_OUTCOME_CAUGHT))
    {
        struct QuestLogEvent_TrainerBattle * trainerData = Alloc(sizeof(*trainerData));
        u16 eventId;
        u16 playerEndingHP;
        u16 playerMaxHP;

        if (gBattleTypeFlags & BATTLE_TYPE_TRAINER)
        {
            switch (gTrainers[gTrainerBattleOpponent_A].trainerClass)
            {
            case TRAINER_CLASS_LEADER:
                eventId = QL_EVENT_DEFEATED_GYM_LEADER;
                break;
            case TRAINER_CLASS_CHAMPION:
                eventId = QL_EVENT_DEFEATED_CHAMPION;
                break;
            case TRAINER_CLASS_ELITE_FOUR:
                eventId = QL_EVENT_DEFEATED_E4_MEMBER;
                break;
            default:
                eventId = QL_EVENT_DEFEATED_TRAINER;
                break;
            }
            trainerData->trainerId = gTrainerBattleOpponent_A;
            if (gBattleTypeFlags & BATTLE_TYPE_DOUBLE)
            {
                trainerData->speciesOpponent = gBattleResults.lastOpponentSpecies;

                // Which of the player's mons to mention as the victor.
                if (GetBattlerSide(gBattleStruct->lastAttackerToFaintOpponent) == B_SIDE_PLAYER)
                    trainerData->speciesPlayer = gBattleMons[gBattleStruct->lastAttackerToFaintOpponent].species;
                else if (gBattleMons[GetBattlerAtPosition(0)].hp != 0)
                    trainerData->speciesPlayer = gBattleMons[GetBattlerAtPosition(0)].species;
                else
                    trainerData->speciesPlayer = gBattleMons[GetBattlerAtPosition(2)].species;

                playerEndingHP = gBattleMons[GetBattlerAtPosition(0)].hp + gBattleMons[GetBattlerAtPosition(2)].hp;
                playerMaxHP = gBattleMons[GetBattlerAtPosition(0)].maxHP + gBattleMons[GetBattlerAtPosition(2)].maxHP;
            }
            else
            {
                trainerData->speciesOpponent = gBattleResults.lastOpponentSpecies;
                trainerData->speciesPlayer = gBattleMons[GetBattlerAtPosition(0)].species;
                playerEndingHP = gBattleMons[GetBattlerAtPosition(0)].hp;
                playerMaxHP = gBattleMons[GetBattlerAtPosition(0)].maxHP;
            }
            trainerData->mapSec = GetCurrentRegionMapSectionId();

            // Fractional HP loss drives the flavor text ("handily" vs "somehow" defeated trainer).
            trainerData->hpFractionId = 0;
            if (playerEndingHP < playerMaxHP / 3 * 2)
                trainerData->hpFractionId++;
            if (playerEndingHP < playerMaxHP / 3)
                trainerData->hpFractionId++;

            SetQuestLogEvent(eventId, (const u16 *)trainerData);
        }
        else
        {
            // Records a battle-recreation scene instead of the normal wild-battle flavor text.
            QL_RecordBattleSnapshotScene(&gLatestBattleMilestoneData);
        }
        Free(trainerData);
    }
}

// Captures the outcome of every qualifying real battle, mirroring TrySetQuestLogBattleEvent's own condition.
void CaptureLatestBattleMilestoneData(void)
{
    if (!(gBattleTypeFlags & (BATTLE_TYPE_LINK | BATTLE_TYPE_OLD_MAN_TUTORIAL | BATTLE_TYPE_POKEDUDE)) && (gBattleOutcome == B_OUTCOME_WON || gBattleOutcome == B_OUTCOME_CAUGHT))
    {
        struct QuestLogMilestone *data = &gLatestBattleMilestoneData;
        // Whichever party slot is active in the opponent's battler position -- NOT always slot 0.
        u8 enemyPartyIndex = gBattlerPartyIndexes[GetBattlerAtPosition(B_POSITION_OPPONENT_LEFT)];

        *data = (struct QuestLogMilestone){};

        data->species = GetMonData(&gEnemyParty[enemyPartyIndex], MON_DATA_SPECIES);
        data->otId = GetMonData(&gEnemyParty[enemyPartyIndex], MON_DATA_OT_ID);
        data->personality = GetMonData(&gEnemyParty[enemyPartyIndex], MON_DATA_PERSONALITY);
        data->level = GetMonData(&gEnemyParty[enemyPartyIndex], MON_DATA_LEVEL);
        GetMonData(&gEnemyParty[enemyPartyIndex], MON_DATA_NICKNAME, data->nickname);

        data->trainerId = (gBattleTypeFlags & BATTLE_TYPE_TRAINER) ? gTrainerBattleOpponent_A : TRAINER_NONE;
        data->wasCaught = (gBattleOutcome == B_OUTCOME_CAUGHT);
        data->mapSec = GetCurrentRegionMapSectionId();

        // Player never faints on a win, so its live HP here is accurate.
        data->playerHP = gBattleMons[GetBattlerAtPosition(B_POSITION_PLAYER_LEFT)].hp;
        data->playerMaxHP = gBattleMons[GetBattlerAtPosition(B_POSITION_PLAYER_LEFT)].maxHP;

        // Player's own mon identity (MILESTONE_TYPE_BATTLE only; unused by starter-catch).
        {
            u8 playerPartyIndex = gBattlerPartyIndexes[GetBattlerAtPosition(B_POSITION_PLAYER_LEFT)];

            data->playerSpecies = GetMonData(&gPlayerParty[playerPartyIndex], MON_DATA_SPECIES);
            data->playerOtId = GetMonData(&gPlayerParty[playerPartyIndex], MON_DATA_OT_ID);
            data->playerPersonality = GetMonData(&gPlayerParty[playerPartyIndex], MON_DATA_PERSONALITY);
            data->playerLevel = GetMonData(&gPlayerParty[playerPartyIndex], MON_DATA_LEVEL);
            GetMonData(&gPlayerParty[playerPartyIndex], MON_DATA_NICKNAME, data->playerNickname);

            // Needed alongside playerExp so the milestone scene can recompute max HP for the pre-KO snapshot.
            data->playerHpIV = GetMonData(&gPlayerParty[playerPartyIndex], MON_DATA_HP_IV);
            data->playerHpEV = GetMonData(&gPlayerParty[playerPartyIndex], MON_DATA_HP_EV);

            // A catch never triggers Cmd_getexp, so QL_GetPreExpGain would be stale -- use live EXP instead.
            data->playerExp = data->wasCaught
                ? GetMonData(&gPlayerParty[playerPartyIndex], MON_DATA_EXP)
                : QL_GetPreExpGain();
        }

        // If it fainted, live HP is trivially 0, so use the rolling pre-faint capture instead.
        data->opponentMaxHP = gBattleMons[GetBattlerAtPosition(B_POSITION_OPPONENT_LEFT)].maxHP;
        if (data->wasCaught)
        {
            data->opponentHP = gBattleMons[GetBattlerAtPosition(B_POSITION_OPPONENT_LEFT)].hp;
            data->causeType = MILESTONE_CAUSE_MOVE;
            data->finishingMove = MOVE_NONE;
            // Cmd_handleballthrow already stamped the catching ball onto MON_DATA_POKEBALL.
            data->ballId = ItemIdToBallId(GetMonData(&gEnemyParty[enemyPartyIndex], MON_DATA_POKEBALL, NULL));
        }
        else
        {
            data->opponentHP = QL_GetPreFaintHP(1);
            data->causeType = QL_GetPreFaintCauseType(1);
            data->finishingMove = (data->causeType == MILESTONE_CAUSE_MOVE) ? gBattleResults.lastUsedMovePlayer : MOVE_NONE;
        }
    }
}

void TrySetQuestLogLinkBattleEvent(void)
{
    s32 partnerIdx;
    s32 opponentIdxs[2];
    u16 eventId;
    s32 i;
    bool32 inUnionRoom;

    if (gBattleTypeFlags & BATTLE_TYPE_LINK)
    {
        struct QuestLogEvent_LinkBattle * data = Alloc(sizeof(*data));
        data->outcome = gBattleOutcome - 1; // 0 = won, 1 = lost, 2 = drew
        if (gBattleTypeFlags & BATTLE_TYPE_MULTI)
        {
            eventId = QL_EVENT_LINK_BATTLED_MULTI;
            GetLinkMultiBattlePlayerIndexes(&partnerIdx, opponentIdxs);
            for (i = 0; i < PLAYER_NAME_LENGTH; i++)
            {
                data->playerNames[0][i] = gLinkPlayers[partnerIdx].name[i];
                data->playerNames[1][i] = gLinkPlayers[opponentIdxs[0]].name[i];
                data->playerNames[2][i] = gLinkPlayers[opponentIdxs[1]].name[i];
            }
        }
        else
        {
            if (gBattleTypeFlags & BATTLE_TYPE_DOUBLE)
                eventId = QL_EVENT_LINK_BATTLED_DOUBLE;
            else
            {
                inUnionRoom = InUnionRoom();
                eventId = QL_EVENT_LINK_BATTLED_SINGLE;
                
                if (inUnionRoom == TRUE)
                    eventId = QL_EVENT_LINK_BATTLED_UNION;
            }

            for (i = 0; i < PLAYER_NAME_LENGTH; i++)
                data->playerNames[0][i] = gLinkPlayers[gBattleStruct->multiplayerId ^ 1].name[i];
        }
        SetQuestLogEvent(eventId, (const u16 *)data);
        Free(data);
    }
}

static void GetLinkMultiBattlePlayerIndexes(s32 * partnerIdx, s32 * opponentIdxs)
{
    s32 i;
    s32 numOpponentsFound = 0;
    u8 partnerId = gLinkPlayers[gBattleStruct->multiplayerId].id ^ 2;
    for (i = 0; i < MAX_BATTLERS_COUNT; i++)
    {
        if (partnerId == gLinkPlayers[i].id)
            *partnerIdx = i;
        else if (i != gBattleStruct->multiplayerId)
            opponentIdxs[numOpponentsFound++] = i;
    }
}
