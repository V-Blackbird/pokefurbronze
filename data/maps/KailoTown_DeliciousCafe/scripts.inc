KailoTown_DeliciousCafe_MapScripts::
	.byte 0

KailoTown_DeliciousCafe_EventScript_LenaHello::
  lock
  textcolor NPC_TEXT_COLOR_FEMALE
  checkplayergender
  goto_if_eq VAR_RESULT, FEMALE, KailoTown_DeliciousCafe_EventScript_LenaTina
  msgbox KailoTown_DeliciousCafe_Text_LenaHelloDan, MSGBOX_YESNO
  goto_if_eq VAR_RESULT, YES, KailoTown_DeliciousCafe_EventScript_LenaDanYes
  msgbox KailoTown_DeliciousCafe_Text_LenaHelloThen
  release
  end

KailoTown_DeliciousCafe_EventScript_LenaTina::
  msgbox KailoTown_DeliciousCafe_Text_LenaHelloTina, MSGBOX_YESNO
  goto_if_eq VAR_RESULT, YES, KailoTown_DeliciousCafe_EventScript_LenaTinaYes
  msgbox KailoTown_DeliciousCafe_Text_LenaHelloThen
  release
  end

KailoTown_DeliciousCafe_EventScript_LenaTinaYes::
  call_if_eq VAR_MAP_SCENE_PALLET_TOWN_PROFESSOR_OAKS_LAB, 1, KailoTown_DeliciousCafe_EventScript_LenaTinaSleeps
  call_if_eq VAR_MAP_SCENE_PALLET_TOWN_PROFESSOR_OAKS_LAB, 4, KailoTown_DeliciousCafe_EventScript_LenaTinaWokeUp
  release
  end

KailoTown_DeliciousCafe_EventScript_LenaTinaSleeps::
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaSleeps
  closemessage
  release
  end

KailoTown_DeliciousCafe_EventScript_LenaTinaWokeUp::
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaWokeUp
  closemessage
  applymovement LOCALID_LENA, KailoTown_DeliciousCafe_Movement_LenaCall
  waitmovement 0
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaCall
  closemessage
  delay 30
  playse SE_EXIT
  addobject LOCALID_DAN_CAFE
  waitse
  applymovement LOCALID_DAN_CAFE, KailoTown_DeliciousCafe_Movement_RivalEntrance
  delay 15
  playse SE_LEDGE
  delay 15
  applymovement LOCALID_LENA, KailoLabYard_Movement_StartBlackbirdMeeting_VictorLookMarie
  applymovement OBJ_EVENT_ID_PLAYER, KailoLabYard_Movement_StartBlackbirdMeeting_VictorLookGilan
  waitmovement 0
  delay 15
  textcolor NPC_TEXT_COLOR_MALE
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaHi
  applymovement LOCALID_DAN_CAFE, KailoLabYard_Movement_StartBlackbirdMeeting_MarieLookVictor
  applymovement OBJ_EVENT_ID_PLAYER, KailoLabYard_Movement_StartBlackbirdMeeting_MarieLookVictor
  waitmovement 0
  textcolor NPC_TEXT_COLOR_FEMALE
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaJump
  textcolor NPC_TEXT_COLOR_MALE
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaSorry
  applymovement LOCALID_DAN_CAFE, KailoLabYard_Movement_StartBlackbirdMeeting_GilanLookVictor
  applymovement OBJ_EVENT_ID_PLAYER, KailoLabYard_Movement_StartBlackbirdMeeting_VictorLookGilan
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaSnubbull
  applymovement LOCALID_DAN_CAFE, KailoLabYard_Movement_StartBlackbirdMeeting_MarieLookVictor
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaCerulean
  textcolor NPC_TEXT_COLOR_FEMALE
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaTakeCare
  textcolor NPC_TEXT_COLOR_MALE
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaBye
  applymovement LOCALID_DAN_CAFE, KailoTown_DeliciousCafe_Movement_RivalOut
  delay 15
  applymovement OBJ_EVENT_ID_PLAYER, KailoLabYard_Movement_StartBlackbirdMeeting_VictorLookMarie
  waitmovement 0
  delay 50
  playse SE_EXIT
  removeobject LOCALID_DAN_CAFE
  textcolor NPC_TEXT_COLOR_FEMALE
  applymovement LOCALID_LENA, KailoTown_DeliciousCafe_Movement_LenaBackOut
  applymovement OBJ_EVENT_ID_PLAYER, KailoLabYard_Movement_StartBlackbirdMeeting_MarieLookVictor
  msgbox KailoTown_DeliciousCafe_Text_LenaTinaBoys
  release
  end

KailoTown_DeliciousCafe_EventScript_LenaDanYes::
  call_if_eq VAR_MAP_SCENE_PALLET_TOWN_PROFESSOR_OAKS_LAB, 1, KailoTown_DeliciousCafe_EventScript_LenaDanSleeps
  call_if_eq VAR_MAP_SCENE_PALLET_TOWN_PROFESSOR_OAKS_LAB, 4, KailoTown_DeliciousCafe_EventScript_LenaDanWokeUp
  release
  end

KailoTown_DeliciousCafe_EventScript_LenaDanSleeps::
  msgbox KailoTown_DeliciousCafe_Text_LenaDanSleeps
  closemessage
  release
  end

KailoTown_DeliciousCafe_EventScript_LenaDanWokeUp::
  msgbox KailoTown_DeliciousCafe_Text_LenaDanWokeUp
  closemessage
  applymovement LOCALID_LENA, KailoTown_DeliciousCafe_Movement_LenaCall
  waitmovement 0
  msgbox KailoTown_DeliciousCafe_Text_LenaDanCall
  closemessage
  delay 30
  playse SE_EXIT
  addobject LOCALID_TINA_CAFE
  waitse
  applymovement LOCALID_TINA_CAFE, KailoTown_DeliciousCafe_Movement_RivalEntrance
  delay 15
  playse SE_LEDGE
  delay 15
  applymovement LOCALID_LENA, KailoLabYard_Movement_StartBlackbirdMeeting_VictorLookMarie
  applymovement OBJ_EVENT_ID_PLAYER, KailoLabYard_Movement_StartBlackbirdMeeting_VictorLookGilan
  waitmovement 0
  delay 15
  textcolor NPC_TEXT_COLOR_FEMALE
  msgbox KailoTown_DeliciousCafe_Text_LenaDanHi
  applymovement LOCALID_TINA_CAFE, KailoLabYard_Movement_StartBlackbirdMeeting_MarieLookVictor
  applymovement OBJ_EVENT_ID_PLAYER, KailoLabYard_Movement_StartBlackbirdMeeting_MarieLookVictor
  waitmovement 0
  textcolor NPC_TEXT_COLOR_FEMALE
  msgbox KailoTown_DeliciousCafe_Text_LenaDanJump
  textcolor NPC_TEXT_COLOR_FEMALE
  msgbox KailoTown_DeliciousCafe_Text_LenaDanSorry
  applymovement LOCALID_TINA_CAFE, KailoLabYard_Movement_StartBlackbirdMeeting_GilanLookVictor
  applymovement OBJ_EVENT_ID_PLAYER, KailoLabYard_Movement_StartBlackbirdMeeting_VictorLookGilan
  msgbox KailoTown_DeliciousCafe_Text_LenaDanSnubbull
  applymovement LOCALID_TINA_CAFE, KailoLabYard_Movement_StartBlackbirdMeeting_MarieLookVictor
  msgbox KailoTown_DeliciousCafe_Text_LenaDanCerulean
  textcolor NPC_TEXT_COLOR_FEMALE
  msgbox KailoTown_DeliciousCafe_Text_LenaDanTakeCare
  textcolor NPC_TEXT_COLOR_FEMALE
  msgbox KailoTown_DeliciousCafe_Text_LenaDanBye
  applymovement LOCALID_TINA_CAFE, KailoTown_DeliciousCafe_Movement_RivalOut
  delay 15
  applymovement OBJ_EVENT_ID_PLAYER, KailoLabYard_Movement_StartBlackbirdMeeting_VictorLookMarie
  waitmovement 0
  delay 50
  playse SE_EXIT
  removeobject LOCALID_TINA_CAFE
  textcolor NPC_TEXT_COLOR_FEMALE
  applymovement LOCALID_LENA, KailoTown_DeliciousCafe_Movement_LenaBackOut
  applymovement OBJ_EVENT_ID_PLAYER, KailoLabYard_Movement_StartBlackbirdMeeting_MarieLookVictor
  msgbox KailoTown_DeliciousCafe_Text_LenaDanBoys
  release
  end

KailoTown_DeliciousCafe_Movement_LenaCall::
  walk_right
  step_end

KailoTown_DeliciousCafe_Movement_RivalEntrance::
  walk_down
  jump_2_down
  walk_in_place_faster_left
  step_end

KailoTown_DeliciousCafe_Movement_RivalOut::
  walk_down
  walk_down
  walk_down
  walk_down
  walk_down
  step_end

KailoTown_DeliciousCafe_Movement_LenaBackOut::
  walk_left
  walk_in_place_down
  step_end
