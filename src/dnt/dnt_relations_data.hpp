// Generated from J:\\dntool\\src\\dnt\\dnt_relations.tsv (the DNT cross-table relations
// asset, 936 high-confidence relations mined from the 848-table client corpus).
// Do not edit by hand: regenerate with the same raw-string wrapper if the TSV changes.
#pragma once

namespace dnt::detail {

inline constexpr char DNT_RELATIONS_TSV[] = R"DNTTSV(# DNT cross-table relations (mined from the 848-table client corpus; see J:\Temp\opencode\dn_fixtures\dnt_relations_report.md)
# tier	family	is_string	column	target_family	label_col	label_is_uistring
uistring	accounteffecttable	0	_Explanation	uistring	uistring.xml <message mid>	0
verified	activemissiontable	0	_MailID	mailtable	_MailText	1
uistring	activemissiontable	0	_TitleNameID	uistring	uistring.xml <message mid>	0
verified	activesettable	0	_MapID	maptable	_MapNameID	1
self_ref	actorcannontable	0	_ItemID	actorcannontable		0
verified	actortable	0	_Class	jobtable	_JobName	1
verified	alteiaboardtable	0	_MapID	maptable	_MapNameID	1
uistring	alteiaboardtable	0	_MapName	uistring	uistring.xml <message mid>	0
verified	alteiapreviewrewardtable	0	_ItemID	itemtable	_NameID	1
uistring	appellationtable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
uistring	appellationtable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	appellationtable	0	_SkillLinkItemID	itemtable	_NameID	1
verified	artifactbookcrafting	0	_NeedItemID1	itemtable	_NameID	1
verified	artifactbookcrafting	0	_OriginalItemID	itemtable	_NameID	1
verified	artifactbookcrafting	0	_RewardItemID	itemtable	_NameID	1
uistring	artifactbookhelptable	0	_HelpDescriptionID	uistring	uistring.xml <message mid>	0
uistring	artifactbookhelptable	0	_HelpTitle	uistring	uistring.xml <message mid>	0
uistring	artifactbookslottable	0	_SlotDescriptionID	uistring	uistring.xml <message mid>	0
uistring	artifactbookslottable	0	_SlotTitle	uistring	uistring.xml <message mid>	0
uistring	artifactbooktable	0	_TabDescriptionID	uistring	uistring.xml <message mid>	0
uistring	artifactbooktable	0	_TabName	uistring	uistring.xml <message mid>	0
uistring	artifactbooktable	0	_TabTitle	uistring	uistring.xml <message mid>	0
uistring	assignmenttable	0	_AssignmentName	uistring	uistring.xml <message mid>	0
verified	assignmenttable	0	_SuggestMercenary	mercenarytable	_MercenaryName	1
verified	automatchingtable	0	_MapID	maptable	_MapNameID	1
uistring	automatchingtable	0	_MapNameStringID	uistring	uistring.xml <message mid>	0
uistring	battlegroundresourcewar	0	_AttackCaptureUIstring	uistring	uistring.xml <message mid>	0
uistring	battlegroundresourcewar	0	_AttackSuccessUIstring	uistring	uistring.xml <message mid>	0
uistring	battlegroundresourcewar	0	_AttackerClickUIstring	uistring	uistring.xml <message mid>	0
uistring	battlegroundresourcewar	0	_DefendCaptureUIstring	uistring	uistring.xml <message mid>	0
uistring	battlegroundresourcewar	0	_DefendSuccessUIstring	uistring	uistring.xml <message mid>	0
uistring	battlegroundresourcewar	0	_DefenderClickUIstring	uistring	uistring.xml <message mid>	0
uistring	battlegroundresourcewar	0	_FlagToolTipUIstring	uistring	uistring.xml <message mid>	0
verified	battlegroundresourcewar	0	_MapID	maptable	_MapNameID	1
verified	battlegroundresourcewar	0	_PropID	proptable	_Name	0
uistring	battlegroundskillleveltable	0	_GuildSkillAlarmID	uistring	uistring.xml <message mid>	0
uistring	battlegroundskillleveltable	0	_SkillExplanationID	uistring	uistring.xml <message mid>	0
verified	battlegroundskillleveltable	1	_StateEffectTableID	stateeffecttable	_StaticName	0
uistring	battlegroundskilltable	0	_NameID	uistring	uistring.xml <message mid>	0
uistring	boardgametable	0	_TileName	uistring	uistring.xml <message mid>	0
uistring	boardmarkertable	0	_MobName	uistring	uistring.xml <message mid>	0
verified	boardrewardtable	0	_MailID	mailtable	_MailText	1
uistring	broochslottable	0	_slotTypeMID	uistring	uistring.xml <message mid>	0
uistring	buddyabilitytable	0	_BuddyName_ID1	uistring	uistring.xml <message mid>	0
uistring	buddyabilitytable	0	_BuddyName_ID2	uistring	uistring.xml <message mid>	0
uistring	buddyabilitytable	0	_BuddyName_ID3	uistring	uistring.xml <message mid>	0
uistring	buddyabilitytable	0	_SlotFixDescriptionID	uistring	uistring.xml <message mid>	0
uistring	buddyprobtable	0	_StarDescriptionID	uistring	uistring.xml <message mid>	0
uistring	buddyprobtable	0	_StarNameID	uistring	uistring.xml <message mid>	0
verified	carnivalaccumulaterewardtable	0	_CarnivalSeason	carnivalseasontable		0
verified	carnivalaccumulaterewardtable	0	_MailID	mailtable	_MailText	1
verified	carnivalaccumulaterewardtable	0	_ShowItemID	itemtable	_NameID	1
verified	carnivalmissiontable	0	_CarnivalSeason	carnivalseasontable		0
verified	carnivalmissiontable	0	_MailID	mailtable	_MailText	1
uistring	carnivalmissiontable	0	_SubTitleNameID	uistring	uistring.xml <message mid>	0
uistring	cashcommodity	0	_DescriptionID	uistring	uistring.xml <message mid>	0
verified	cashcommodity	0	_ItemID01	itemtable	_NameID	1
verified	cashcommodity	0	_ItemID02	itemtable	_NameID	1
verified	cashcommodity	0	_ItemID03	itemtable	_NameID	1
verified	cashcommodity	0	_ItemID04	itemtable	_NameID	1
self_ref	cashcommodity	0	_KeyLinkSN	cashcommodity		0
self_ref	cashcommodity	0	_LinkSN01	cashcommodity		0
uistring	cashcommodity	0	_NameID	uistring	uistring.xml <message mid>	0
self_ref	cashcommodity	0	_SN	cashcommodity		0
verified	cashdisjointorinfotable	0	_Item1Index	itemtable	_NameID	1
verified	cashdisjointorinfotable	0	_Item3Index	itemtable	_NameID	1
verified	cashdisjointorinfotable	0	_Item4Index	itemtable	_NameID	1
verified	cashgoodsinfotable	0	_ItemID	itemtable	_NameID	1
uistring	cashgoodsinfotable	0	_StringID	uistring	uistring.xml <message mid>	0
verified_data	cashlimittable	0	_SN	cashcommodity	_NameID	1
verified_data	cashpackagetable	0	_CommodityID00	cashcommodity	_NameID	1
verified_data	cashpackagetable	0	_CommodityID01	cashcommodity	_NameID	1
verified_data	cashpackagetable	0	_CommodityID02	cashcommodity	_NameID	1
verified_data	cashpackagetable	0	_CommodityID03	cashcommodity	_NameID	1
verified_data	cashpackagetable	0	_CommodityID04	cashcommodity	_NameID	1
verified_data	cashpackagetable	0	_SN	cashcommodity	_NameID	1
uistring	cashrecommend	0	_DescriptionID	uistring	uistring.xml <message mid>	0
uistring	cashrecommend	0	_NameID	uistring	uistring.xml <message mid>	0
uistring	cashrecommend	0	_TargetNameID	uistring	uistring.xml <message mid>	0
verified	chaoscuberesulttable	0	_ItemID	itemtable	_NameID	1
verified	chaoscubestufftable	0	_ItemID	itemtable	_NameID	1
verified	charmitemprobtable	0	_ItemID	itemtable	_NameID	1
verified	charmitemtable	0	_ItemID	itemtable	_NameID	1
uistring	charmitemtable	0	_ItemNameID	uistring	uistring.xml <message mid>	0
verified	charmitemtable	0	_ItemOption	itemoption		0
uistring	clonenoticetable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	collectionbooktable	0	_Appellation1	appellationtable	_NameID	1
verified	collectionbooktable	0	_Appellation2	appellationtable	_NameID	1
verified	collectionbooktable	0	_Appellation3	appellationtable	_NameID	1
verified	collectionbooktable	0	_Appellation4	appellationtable	_NameID	1
verified	collectionbooktable	0	_Appellation5	appellationtable	_NameID	1
verified	collectionbooktable	0	_Appellation6	appellationtable	_NameID	1
verified	collectionbooktable	0	_Appellation7	appellationtable	_NameID	1
verified	collectionbooktable	0	_Appellation8	appellationtable	_NameID	1
verified	collectionbooktable	0	_Mail2	mailtable	_MailText	1
uistring	collectionbooktable	0	_TitleID	uistring	uistring.xml <message mid>	0
uistring	collectioneventtable	0	_AlbumName	uistring	uistring.xml <message mid>	0
verified	combinedshoptable	0	_PurchaseItem1	itemtable	_NameID	1
verified	combinedshoptable	0	_PurchaseItem2	itemtable	_NameID	1
uistring	combinedshoptable	0	_TabNameID	uistring	uistring.xml <message mid>	0
verified	combinedshoptable	0	_itemindex	itemtable	_NameID	1
verified	companiontable	0	_MapID	maptable	_MapNameID	1
verified	costumepreviewtable	0	_Weapon	weapontable		0
verified	costumepreviewtable	0	_Weapon1	weapontable		0
verified	cptable	0	_MapIndex	maptable	_MapNameID	1
verified	dailycashshopreward	0	_ItemID	itemtable	_NameID	1
verified	dailymissiontable	0	_MailID	mailtable	_MailText	1
uistring	dailymissiontable	0	_SubTitleNameID	uistring	uistring.xml <message mid>	0
uistring	dailymissiontable	0	_TitleNameID	uistring	uistring.xml <message mid>	0
verified	defaultcreatetable	0	_ClassID	jobtable	_JobName	1
verified	defaultcreatetable	0	_CostumePreviewID1	costumepreviewtable		0
verified	defaultcreatetable	0	_CostumePreviewID2	costumepreviewtable		0
verified	defaultcreatetable	0	_CostumePreviewID3	costumepreviewtable		0
verified	defaultcreatetable	0	_CreatePropID	proptable	_Name	0
verified	defaultcreatetable	0	_CreateTutorialMapIndex	maptable	_MapNameID	1
verified	defaultcreatetable	0	_DefaultItem1	itemtable	_NameID	1
verified	defaultcreatetable	0	_DefaultItem2	itemtable	_NameID	1
verified	defaultcreatetable	0	_DefaultSkill1	skilltable	_NameID	1
verified	defaultcreatetable	0	_DefaultSkill2	skilltable	_NameID	1
verified	defaultcreatetable	0	_DefaultSkill3	skilltable	_NameID	1
verified	defaultcreatetable	0	_DefaultSkill4	skilltable	_NameID	1
verified	defaultcreatetable	0	_DefaultSkill5	skilltable	_NameID	1
verified	defaultcreatetable	0	_DefaultSkill6	skilltable	_NameID	1
verified	defaultcreatetable	0	_DefaultSkill7	skilltable	_NameID	1
verified	defaultcreatetable	0	_JobCode1	jobtable	_JobName	1
verified	defaultcreatetable	0	_Weapon1	weapontable		0
verified	defaultcreatetable	0	_Weapon2	weapontable		0
verified	disjointorinfotable	0	_Item1Index	itemtable	_NameID	1
verified	disjointorinfotable	0	_Item2Index	itemtable	_NameID	1
verified	disjointorinfotable	0	_Item3Index	itemtable	_NameID	1
verified	disjointorinfotable	0	_Item4Index	itemtable	_NameID	1
verified	disjointorinfotable	0	_Item5Index	itemtable	_NameID	1
verified	dngfriendshiptable	0	_EnterMapID	maptable	_MapNameID	1
verified	dngrewardtable	0	_Mail1	mailtable	_MailText	1
verified	dngrewardtable	0	_Mail2	mailtable	_MailText	1
uistring	dnpassmissiontable	0	_MissionnameID	uistring	uistring.xml <message mid>	0
verified	dnpassrewardtable	0	_RewardMailID1	mailtable	_MailText	1
verified	dnpassrewardtable	0	_RewardMailID2	mailtable	_MailText	1
uistring	doliseventtable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
uistring	doliseventtable	0	_DolisDescriptionID	uistring	uistring.xml <message mid>	0
uistring	doliseventtable	0	_TitleID	uistring	uistring.xml <message mid>	0
verified	dwccreatetable	0	_DefaultSkill1	skilltable	_NameID	1
verified	dwccreatetable	0	_DefaultSkill2	skilltable	_NameID	1
verified	dwccreatetable	0	_DefaultSkill3	skilltable	_NameID	1
verified	dwccreatetable	0	_DefaultSkill4	skilltable	_NameID	1
verified	dwccreatetable	0	_DefaultSkill5	skilltable	_NameID	1
verified	dwccreatetable	0	_DefaultSkill6	skilltable	_NameID	1
uistring	dwccreatetable	0	_JobName	uistring	uistring.xml <message mid>	0
verified	dwccreatetable	0	_Jobcode1	jobtable	_JobName	1
verified	dwccreatetable	0	_Jobcode2	jobtable	_JobName	1
uistring	emergencetable	0	_EventSubTitileName	uistring	uistring.xml <message mid>	0
uistring	emergencetable	0	_EventTitleName	uistring	uistring.xml <message mid>	0
verified	emergencetable	0	_MonsterCompoundID1	monstercompoundtable		0
verified	emergencetable	0	_MonsterCompoundID2	monstercompoundtable		0
verified	emergencetable	0	_MonsterCompoundID3	monstercompoundtable		0
verified_data	enchantmaintable	0	_EnchantID	enchantmaxstatetable		0
verified_data	enchantmaintable	0	_NeedItemTableID	enchantneeditemtable		0
verified_data	enchantmaintable	0	_StateID	enchantmaxstatetable		0
verified	enchantneeditemtable	0	_NeedItemID1	itemtable	_NameID	1
verified_data	enchanttable	0	_DisjointDrop	itemdroptable		0
verified	enchanttable	0	_NeedItemID1	itemtable	_NameID	1
verified	enchanttable	0	_NeedItemID2	itemtable	_NameID	1
verified	enchanttable	0	_NeedItemID3	itemtable	_NameID	1
verified	enchanttable	0	_NeedItemID4	itemtable	_NameID	1
verified	enchanttransferitemtable	0	_ItemID	itemtable	_NameID	1
verified	equalfixstatetable	0	_JobID	jobtable	_JobName	1
verified	equalleveltable	0	_JobID	jobtable	_JobName	1
uistring	equipmentbooktable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
verified	equipmentbooktable	0	_ItemID	itemtable	_NameID	1
uistring	equipmentbooktable	0	_TabNameID	uistring	uistring.xml <message mid>	0
uistring	eventactivitymissiontable	0	_DescribeID	uistring	uistring.xml <message mid>	0
uistring	eventactivitytable	0	_DescribeID	uistring	uistring.xml <message mid>	0
self_ref	eventactivitytable	0	_EventActivityParam	eventactivitytable		0
uistring	eventactivitytable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	everydayeventtable	0	_CashMailID	mailtable	_MailText	1
verified	everydayeventtable	0	_MailID	mailtable	_MailText	1
uistring	exchange	0	_NameID	uistring	uistring.xml <message mid>	0
uistring	exdifficultylisttable	0	_ExDifficultyMiniMapName	uistring	uistring.xml <message mid>	0
uistring	exdifficultylisttable	0	_ExDifficultyName	uistring	uistring.xml <message mid>	0
verified	fairytypetable	0	_ItemID	itemtable	_NameID	1
uistring	feattable	0	_HistoryTitleNameID	uistring	uistring.xml <message mid>	0
verified	feattable	0	_MailID	mailtable	_MailText	1
uistring	feattable	0	_SubTitleNameID	uistring	uistring.xml <message mid>	0
uistring	feattable	0	_TitleNameID	uistring	uistring.xml <message mid>	0
verified	fishingareatable	0	_FishingPointID	fishingpointtable		0
verified	fishingrewardtable	0	_MailID	mailtable	_MailText	1
uistring	gachasetitemjp	0	_SetName	uistring	uistring.xml <message mid>	0
uistring	gesturetable	0	_DescID	uistring	uistring.xml <message mid>	0
uistring	gesturetable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	glyphskillcontrol	0	_RemoveSkillID	skilltable	_NameID	1
uistring	glyphskilltable	1	_SummaryDescription	uistring	uistring.xml <message mid>	0
uistring	glyphslottable	0	_OpenDescriptionID	uistring	uistring.xml <message mid>	0
verified	goblinpassrewardtable	0	_RewardMailID1	mailtable	_MailText	1
verified	goblinpassrewardtable	0	_RewardMailID2	mailtable	_MailText	1
verified	goblinpassrewardtable	0	_RewardMailID3	mailtable	_MailText	1
uistring	growupsupporttable	0	_CategoryMID	uistring	uistring.xml <message mid>	0
verified	growupsupporttable	0	_HelpID	helptable	_HtmlName	0
verified	growupsupporttable	0	_MailID	mailtable	_MailText	1
uistring	growupsupporttable	0	_SubCategoryMID	uistring	uistring.xml <message mid>	0
uistring	growupsupporttable	0	_SubTitleMID	uistring	uistring.xml <message mid>	0
uistring	growupsupporttable	0	_TipMID	uistring	uistring.xml <message mid>	0
uistring	growupsupporttable	0	_TitleMID	uistring	uistring.xml <message mid>	0
verified	guidemissiontable	0	_MissionID	missiontable	_TitleNameID	1
uistring	guidepopup	0	_DescriptionID	uistring	uistring.xml <message mid>	0
verified	guildattendancereward	0	_RewardMail	mailtable	_MailText	1
self_ref	guildleveltable	0	_GuildLevel	guildleveltable		0
verified	guildmissionrepeattable	0	_GuildMissionGrade	guildmissiontable	_TitleNameID	1
verified	guildmissiontable	0	_MailID	mailtable	_MailText	1
uistring	guildmissiontable	0	_SubTitleNameID	uistring	uistring.xml <message mid>	0
uistring	guildmissiontable	0	_TitleNameID	uistring	uistring.xml <message mid>	0
uistring	guildnestranktable	0	_RewardGradeString	uistring	uistring.xml <message mid>	0
verified	guildreputegraderewardtable	0	_ReputeGrade	reputetable		0
verified	guildreputegraderewardtable	0	_ShowMailID	mailtable	_MailText	1
verified	guildreputegradetable	0	_ReputeGrade	reputetable		0
uistring	guildreputegradetable	0	_ReputeGradeToolTip	uistring	uistring.xml <message mid>	0
uistring	guildrewardtable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
uistring	guildrewardtable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	guildrewardtable	0	_NeedGuildLevel	guildleveltable		0
verified	guildrewardtable	0	_TooltipItemID	itemtable	_NameID	1
verified	guildsteletable	0	_MailID	mailtable	_MailText	1
verified	guildtable	0	_GuildLevel	guildleveltable		0
verified	guildtotaldamagerewardtable	0	_RewardMailID	mailtable	_MailText	1
verified	guildtotaldamagerewardtable	0	_ShowMailID	mailtable	_MailText	1
verified	guildwarmailtable	0	_MailID1	mailtable	_MailText	1
verified	guildwarmailtable	0	_MailID2	mailtable	_MailText	1
verified	helpkeywordtable	0	_HelpID	helptable	_HtmlName	0
uistring	helpkeywordtable	0	_VitalkeywordID	uistring	uistring.xml <message mid>	0
verified	herobattlefieldrankrewardtable	0	ItemID1	itemtable	_NameID	1
verified	herobattlefieldrankrewardtable	0	MailID	mailtable	_MailText	1
verified	heroskilldefinetable	0	_HeroSkillID	skilltable	_NameID	1
verified	heroskilldefinetable	0	_JobID	jobtable	_JobName	1
uistring	imprintingguidetable	0	_UIString	uistring	uistring.xml <message mid>	0
uistring	inputtextpopuptable	0	_PopUpMessageString	uistring	uistring.xml <message mid>	0
uistring	inputtextpopuptable	0	_PopUpSubMessageString	uistring	uistring.xml <message mid>	0
uistring	inputtextpopuptable	0	_TextCode	uistring	uistring.xml <message mid>	0
verified	instantitemtable	0	_ItemID	itemtable	_NameID	1
verified	instantlyusetable	0	_ItemID	itemtable	_NameID	1
self_ref	itemcategorytable	0	_ItemCategoryType	itemcategorytable		0
uistring	itemcategorytable	0	_NameID	uistring	uistring.xml <message mid>	0
uistring	itemchangetable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	itemchangetable	0	_OriginalItemID	itemtable	_NameID	1
verified	itemchangetable	0	_RewardItemID	itemtable	_NameID	1
verified	itemchangetable	0	_ViewItemID	itemtable	_NameID	1
verified	itemcompoundgrouptable	0	_JobClass	jobtable	_JobName	1
uistring	itemcompoundgrouptable	0	_PartsNameID	uistring	uistring.xml <message mid>	0
uistring	itemcompoundtable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
uistring	itemcompoundtable	0	_Explanation	uistring	uistring.xml <message mid>	0
verified	itemcompoundtable	0	_FailItemID1	itemtable	_NameID	1
uistring	itemcompoundtable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	itemcompoundtable	0	_SuccessAwardItem1	itemtable	_NameID	1
verified	itemcompoundtable	0	_SuccessItemID1	itemtable	_NameID	1
verified_data	itemdropgrouptable	0	_DropID	itemdroptable		0
verified	itemdroptable	0	_Item10Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item11Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item12Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item13Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item14Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item15Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item16Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item17Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item18Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item19Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item1Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item1Info	itemtable	_NameID	1
verified	itemdroptable	0	_Item2Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item2Info	itemtable	_NameID	1
verified	itemdroptable	0	_Item3Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item3Info	itemtable	_NameID	1
verified	itemdroptable	0	_Item4Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item4Info	itemtable	_NameID	1
verified	itemdroptable	0	_Item5Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item6Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item7Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item8Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item8Info	itemtable	_NameID	1
verified	itemdroptable	0	_Item9Index	itemtable	_NameID	1
verified	itemdroptable	0	_Item9Info	itemtable	_NameID	1
verified	itemgrouptable	0	_ItemID	itemtable	_NameID	1
uistring	itemnoticetable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
uistring	itemnoticetable	0	_NameID	uistring	uistring.xml <message mid>	0
uistring	itemtable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
verified	itemtable	0	_ItemCategoryType	itemcategorytable	_NameID	1
uistring	itemtable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	itemtable	1	_NeedJobClass	jobtable	_JobName	1
verified	itemtable	0	_SkillID	skilltable	_NameID	1
uistring	itemtable	0	_TierName	uistring	uistring.xml <message mid>	0
uistring	itemuseinfotable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
uistring	jobtable	0	_CoreStatusNameID	uistring	uistring.xml <message mid>	0
uistring	jobtable	0	_JobDescriptionID	uistring	uistring.xml <message mid>	0
uistring	jobtable	0	_JobName	uistring	uistring.xml <message mid>	0
self_ref	jobtable	0	_ParentJob	jobtable		0
verified	keepboxprovideitemtable	0	_ItemID	itemtable	_NameID	1
verified	keepboxprovideitemtable	0	_ItemOption	itemoption		0
uistring	keepboxprovideitemtable	0	_TypeMID	uistring	uistring.xml <message mid>	0
uistring	labyrinthweeklyrewardtable	0	_LabyrinthName	uistring	uistring.xml <message mid>	0
verified	labyrinthweeklyrewardtable	0	_MailID	mailtable	_MailText	1
verified	labyrinthweeklyrewardtable	0	_MailID2	mailtable	_MailText	1
verified	ladderranktable	0	_RewardMail	mailtable	_MailText	1
uistring	ladderranktable	0	_TierUIString	uistring	uistring.xml <message mid>	0
verified	levelupboxchecktable	0	_CheckItemID01	itemtable	_NameID	1
verified	levelupeventtable	0	_CashMailID	mailtable	_MailText	1
verified	limitequipmenttable	0	_TargetItemID	itemtable	_NameID	1
verified	mailtable	0	_MailPresentItem1	itemtable	_NameID	1
verified	mailtable	0	_MailPresentItem2	itemtable	_NameID	1
verified	mailtable	0	_MailPresentItem3	itemtable	_NameID	1
verified	mailtable	0	_MailPresentItem4	itemtable	_NameID	1
uistring	mailtable	0	_MailText	uistring	uistring.xml <message mid>	0
uistring	mailtable	0	_MailTitle	uistring	uistring.xml <message mid>	0
verified	makeitemcookingtable	0	_MakeItemID	itemtable	_NameID	1
verified	makeitemcookingtable	0	_MaterialItem1ID	itemtable	_NameID	1
verified	makeitemcookingtable	0	_MaterialItem2ID	itemtable	_NameID	1
verified	makeitemcookingtable	0	_MaterialItem3ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_MakeItem1ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_MakeItem2ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_MakeItem3ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_MakeItem4ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_MakeItem5ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_MaterialItem1ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_MaterialItem2ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_MaterialItem3ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_MaterialItem4ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_MaterialItem5ID	itemtable	_NameID	1
verified	makeitemrecipetable	0	_ToolItem1ID	itemtable	_NameID	1
uistring	mapallowpotiontypetable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
verified	mapgatetable	0	_MapIndex	maptable	_MapNameID	1
self_ref	maptable	0	_ClearDungeonTableID_Chaos	maptable		0
self_ref	maptable	0	_ClearDungeonTableID_Easy	maptable		0
self_ref	maptable	0	_ClearDungeonTableID_Hard	maptable		0
self_ref	maptable	0	_ClearDungeonTableID_Hell	maptable		0
self_ref	maptable	0	_ClearDungeonTableID_Nightmare	maptable		0
self_ref	maptable	0	_ClearDungeonTableID_Normal	maptable		0
self_ref	maptable	0	_ClearDungeonTableID_VeryHard	maptable		0
verified	maptable	0	_EnterConditionTableID	stageentertable	_StageGradeToolTip	1
uistring	maptable	0	_Gate11_Title	uistring	uistring.xml <message mid>	0
self_ref	maptable	0	_Gate1_MapIndex	maptable		0
self_ref	maptable	1	_Gate1_MapIndex_txt	maptable		0
verified	maptable	0	_Gate1_PropIndex1	proptable	_Name	0
uistring	maptable	0	_Gate1_Title	uistring	uistring.xml <message mid>	0
self_ref	maptable	0	_Gate2_MapIndex	maptable		0
self_ref	maptable	1	_Gate2_MapIndex_txt	maptable		0
verified	maptable	0	_Gate2_PropIndex1	proptable	_Name	0
uistring	maptable	0	_Gate2_Title	uistring	uistring.xml <message mid>	0
verified	maptable	0	_Gate3_PropIndex1	proptable	_Name	0
uistring	maptable	0	_Gate3_Title	uistring	uistring.xml <message mid>	0
verified	maptable	0	_Gate4_PropIndex1	proptable	_Name	0
uistring	maptable	0	_Gate4_Title	uistring	uistring.xml <message mid>	0
verified	maptable	0	_Gate5_PropIndex1	proptable	_Name	0
uistring	maptable	0	_Gate5_Title	uistring	uistring.xml <message mid>	0
verified	maptable	0	_Gate6_PropIndex1	proptable	_Name	0
uistring	maptable	0	_Gate6_Title	uistring	uistring.xml <message mid>	0
verified	maptable	0	_Gate7_PropIndex1	proptable	_Name	0
verified	maptable	0	_Gate8_PropIndex1	proptable	_Name	0
uistring	maptable	0	_LevelUIString	uistring	uistring.xml <message mid>	0
uistring	maptable	0	_MapInfoString	uistring	uistring.xml <message mid>	0
uistring	maptable	0	_MapNameID	uistring	uistring.xml <message mid>	0
uistring	maptable	0	_SummaryStringID	uistring	uistring.xml <message mid>	0
self_ref	maptable	0	_ToolNameIndex1	maptable		0
self_ref	maptable	0	_ToolNameIndex2	maptable		0
verified	maptable	0	_WeatherID	weathertable		0
verified	matchinglevelchecktable	0	_CheckMission	missiontable	_TitleNameID	1
uistring	matchinglevelchecktable	0	_MatchingUIString	uistring	uistring.xml <message mid>	0
verified	maxenchantlevelitemchangetable	0	_OriginalItemID	itemtable	_NameID	1
verified	maxenchantlevelitemchangetable	0	_RewardItemID	itemtable	_NameID	1
verified	maxlevelguide	0	_MailID	mailtable	_MailText	1
uistring	maxlevelguide	0	_SubTitleNameID	uistring	uistring.xml <message mid>	0
uistring	maxlevelguide	0	_TitleNameID	uistring	uistring.xml <message mid>	0
self_ref	mercenarychattable	0	_MercenaryChatGroup	mercenarychattable		0
verified	mercenarycombineresulttable	0	_ItemID	itemtable	_NameID	1
self_ref	mercenaryleveltable	0	_MercenaryLevel	mercenaryleveltable		0
verified	mercenarytable	0	_MercenaryChatGroup	mercenarychattable		0
uistring	mercenarytable	0	_MercenaryName	uistring	uistring.xml <message mid>	0
verified	mercenarytable	0	_MonsterID	monstertable	_NameID	1
verified	missionboxlisttable	0	_MissionGroupID	missiontable	_TitleNameID	1
uistring	missionboxlisttable	0	_SubTitleNameID	uistring	uistring.xml <message mid>	0
verified	missionboxtable	0	_MailID	mailtable	_MailText	1
verified	missionboxtable	0	_MasterKeyItem	itemtable	_NameID	1
verified	missionboxtable	0	_MissionGroupID	missiontable	_TitleNameID	1
uistring	missionboxtable	0	_TitleNameID	uistring	uistring.xml <message mid>	0
verified	missionrewardtable	0	_MailID	mailtable	_MailText	1
verified	missiontable	0	_MailID	mailtable	_MailText	1
verified	missiontable	0	_RewardAppellation	appellationtable	_NameID	1
uistring	missiontable	0	_SubTitleNameID	uistring	uistring.xml <message mid>	0
uistring	missiontable	0	_TitleNameID	uistring	uistring.xml <message mid>	0
uistring	mobileenchanttable	0	_TargetItemID	uistring	uistring.xml <message mid>	0
verified	modesettable	0	_MonsterID	monstertable	_NameID	1
verified	moncastageplayrewardtable	0	_ItemDropID1	itemdroptable		0
verified	moncastageplayrewardtable	0	_ItemDropID2	itemdroptable		0
verified	monsterbooktable	0	_CardItemID	itemtable	_NameID	1
uistring	monsterbooktable	0	_CardName	uistring	uistring.xml <message mid>	0
verified	monstercardenchanttable	0	_CardenchantItem1	itemtable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_1	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_10	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_11	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_12	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_13	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_14	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_15	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_2	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_3	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_4	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_5	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_6	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_7	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_8	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID1_9	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_1	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_10	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_11	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_12	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_13	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_14	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_15	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_2	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_3	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_4	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_5	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_6	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_7	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_8	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID2_9	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_1	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_10	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_11	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_12	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_13	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_14	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_15	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_2	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_3	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_4	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_5	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_6	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_7	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_8	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID3_9	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_1	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_10	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_11	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_12	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_13	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_14	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_15	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_2	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_3	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_4	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_5	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_6	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_7	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_8	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID4_9	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_1	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_10	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_11	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_12	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_13	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_14	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_15	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_2	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_3	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_4	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_5	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_6	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_7	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_8	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID5_9	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_1	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_10	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_11	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_12	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_13	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_14	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_15	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_2	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_3	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_4	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_5	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_6	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_7	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_8	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID6_9	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_1	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_10	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_11	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_2	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_3	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_4	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_5	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_6	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_7	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_8	monstertable	_NameID	1
verified	monstercompoundtable	0	_MonsterTableID7_9	monstertable	_NameID	1
verified	monstergolddroptable	0	_monsterid	monstertable	_NameID	1
verified	monstergrouptable	0	_MonsterID1	monstertable	_NameID	1
verified	monstergrouptable	0	_MonsterID2	monstertable	_NameID	1
verified	monstergrouptable	0	_MonsterID3	monstertable	_NameID	1
verified	monstergrouptable	0	_MonsterID4	monstertable	_NameID	1
verified	monstergrouptable	0	_MonsterID5	monstertable	_NameID	1
verified	monstergrouptable	0	_MonsterID6	monstertable	_NameID	1
verified	monstergrouptable	0	_MonsterID7	monstertable	_NameID	1
verified	monstergrouptable	0	_MonsterID8	monstertable	_NameID	1
verified_data	monstergrouptable	0	_MonsterID9	monstersettable		0
verified	monsterpartstable	0	_DeadSkillIndex	skilltable	_NameID	1
uistring	monsterpartstable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	monsterskilltable	0	_SkillIndex1	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex10	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex11	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex12	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex13	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex14	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex15	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex16	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex17	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex18	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex19	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex2	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex20	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex21	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex22	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex23	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex24	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex25	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex26	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex27	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex28	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex29	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex3	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex30	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex31	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex32	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex33	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex34	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex35	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex36	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex37	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex38	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex39	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex4	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex40	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex41	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex42	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex43	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex44	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex45	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex46	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex47	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex48	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex49	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex5	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex50	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex51	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex52	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex53	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex54	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex55	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex56	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex57	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex58	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex59	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex6	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex60	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex61	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex62	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex63	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex64	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex65	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex66	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex67	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex68	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex69	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex7	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex70	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex71	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex72	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex73	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex74	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex75	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex76	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex77	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex78	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex79	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex8	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex80	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex81	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex82	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex83	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex84	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex85	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex86	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex87	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex88	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex89	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex9	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex90	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex91	skilltable	_NameID	1
verified	monsterskilltable	0	_SkillIndex92	skilltable	_NameID	1
verified	monsterskilltransformtable	0	_SkillIndex1	skilltable	_NameID	1
verified	monsterskilltransformtable	0	_SkillIndex2	skilltable	_NameID	1
verified	monsterskilltransformtable	0	_SkillIndex3	skilltable	_NameID	1
verified	monsterskilltransformtable	0	_SkillIndex4	skilltable	_NameID	1
verified	monsterskilltransformtable	0	_SkillIndex5	skilltable	_NameID	1
verified	monsterskilltransformtable	0	_SkillIndex6	skilltable	_NameID	1
verified	monsterskilltransformtable	0	_SkillIndex7	skilltable	_NameID	1
verified	monsterskilltransformtable	0	_SkillIndex8	skilltable	_NameID	1
verified	monstertable	0	_ActorTableID	actortable	_StaticName	0
verified	monstertable	0	_AllowEffectIndex	stateeffecttable	_StaticName	0
verified	monstertable	1	_AllowEffectIndex_New	stateeffecttable	_StaticName	0
verified	monstertable	0	_MonsterPartsIndex1	monsterpartstable		0
verified	monstertable	0	_MonsterPartsIndex2	monsterpartstable		0
uistring	monstertable	0	_NameID	uistring	uistring.xml <message mid>	0
verified_data	monstertable	0	_SkillTable	monsterskilltable		0
verified	monstertable	0	_Weapon1Index	weapontable		0
verified	monstertable	0	_Weapon2Index	weapontable		0
verified	monstertransformtable	0	_ActorTableID	actortable	_StaticName	0
verified_data	monstertransformtable	0	_SkillTable	monsterskilltransformtable		0
verified	monstertransformtable	0	_Weapon1Index	weapontable		0
verified	monstertransformtable	0	_Weapon2Index	weapontable		0
verified	monsterweighttable	0	_MonsterTableIndex	monstertable	_NameID	1
verified	nameditemtable	0	_Item_ID	itemtable	_NameID	1
verified	nameditemtable	0	_NamedItem_ID	itemtable	_NameID	1
uistring	nameditemtable	0	_UistringIndex	uistring	uistring.xml <message mid>	0
verified	nestphaserewardtable	0	_MapID	maptable	_MapNameID	1
uistring	nestphaserewardtable	0	_MonsterName	uistring	uistring.xml <message mid>	0
verified	nesttraningmodetable	0	MapID	maptable	_MapNameID	1
verified	nesttraningmodetable	0	StartPoint1MapID	maptable	_MapNameID	1
verified	nesttraningmodetable	0	StartPoint2MapID	maptable	_MapNameID	1
verified	nesttraningmodetable	0	StartPoint3MapID	maptable	_MapNameID	1
verified	nesttraningmodetable	0	StartPoint4MapID	maptable	_MapNameID	1
verified	newftgtable	0	_VIPGrade	vipgradetable	_VipNameID	1
verified	npchidetable	0	_MapID	maptable	_MapNameID	1
verified	npchidetable	0	_NpcID	npctable	_NameID	1
uistring	npcreactiontable	0	_GuildMissionEndNpcTalk1	uistring	uistring.xml <message mid>	0
uistring	npcreactiontable	0	_GuildMissionEndNpcTalk2	uistring	uistring.xml <message mid>	0
uistring	npcreactiontable	0	_GuildMissionNpcTalk1	uistring	uistring.xml <message mid>	0
uistring	npcreactiontable	0	_GuildMissionNpcTalk2	uistring	uistring.xml <message mid>	0
verified	npcreactiontable	0	_NpcID	npctable	_NameID	1
uistring	npcreactiontable	0	_NpcTalk1	uistring	uistring.xml <message mid>	0
uistring	npcreactiontable	0	_NpcTalk2	uistring	uistring.xml <message mid>	0
uistring	npcreactiontable	0	_NpcTalk3	uistring	uistring.xml <message mid>	0
uistring	npcreactiontable	0	_NpcTalk4	uistring	uistring.xml <message mid>	0
uistring	npcreactiontable	0	_NpcTalk5	uistring	uistring.xml <message mid>	0
verified	npctable	0	_ActorIndex	actortable	_StaticName	0
uistring	npctable	0	_FunctionDescriptionID	uistring	uistring.xml <message mid>	0
verified	npctable	1	_MapIndex	maptable	_MapNameID	1
uistring	npctable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	npctable	0	_NpcJobIndex	jobtable	_JobName	1
verified	npctable	0	_Quest1	questtable	_Name	0
verified	npctable	0	_Quest10	questtable	_Name	0
verified	npctable	0	_Quest11	questtable	_Name	0
verified	npctable	0	_Quest12	questtable	_Name	0
verified	npctable	0	_Quest13	questtable	_Name	0
verified	npctable	0	_Quest14	questtable	_Name	0
verified	npctable	0	_Quest15	questtable	_Name	0
verified	npctable	0	_Quest16	questtable	_Name	0
verified	npctable	0	_Quest17	questtable	_Name	0
verified	npctable	0	_Quest18	questtable	_Name	0
verified	npctable	0	_Quest19	questtable	_Name	0
verified	npctable	0	_Quest2	questtable	_Name	0
verified	npctable	0	_Quest20	questtable	_Name	0
verified	npctable	0	_Quest21	questtable	_Name	0
verified	npctable	0	_Quest22	questtable	_Name	0
verified	npctable	0	_Quest23	questtable	_Name	0
verified	npctable	0	_Quest24	questtable	_Name	0
verified	npctable	0	_Quest25	questtable	_Name	0
verified	npctable	0	_Quest26	questtable	_Name	0
verified	npctable	0	_Quest27	questtable	_Name	0
verified	npctable	0	_Quest28	questtable	_Name	0
verified	npctable	0	_Quest29	questtable	_Name	0
verified	npctable	0	_Quest3	questtable	_Name	0
verified	npctable	0	_Quest30	questtable	_Name	0
verified	npctable	0	_Quest31	questtable	_Name	0
verified	npctable	0	_Quest32	questtable	_Name	0
verified	npctable	0	_Quest33	questtable	_Name	0
verified	npctable	0	_Quest34	questtable	_Name	0
verified	npctable	0	_Quest35	questtable	_Name	0
verified	npctable	0	_Quest36	questtable	_Name	0
verified	npctable	0	_Quest37	questtable	_Name	0
verified	npctable	0	_Quest38	questtable	_Name	0
verified	npctable	0	_Quest39	questtable	_Name	0
verified	npctable	0	_Quest4	questtable	_Name	0
verified	npctable	0	_Quest40	questtable	_Name	0
verified	npctable	0	_Quest41	questtable	_Name	0
verified	npctable	0	_Quest42	questtable	_Name	0
verified	npctable	0	_Quest43	questtable	_Name	0
verified	npctable	0	_Quest44	questtable	_Name	0
verified	npctable	0	_Quest45	questtable	_Name	0
verified	npctable	0	_Quest46	questtable	_Name	0
verified	npctable	0	_Quest47	questtable	_Name	0
verified	npctable	0	_Quest48	questtable	_Name	0
verified	npctable	0	_Quest49	questtable	_Name	0
verified	npctable	0	_Quest5	questtable	_Name	0
verified	npctable	0	_Quest6	questtable	_Name	0
verified	npctable	0	_Quest7	questtable	_Name	0
verified	npctable	0	_Quest8	questtable	_Name	0
verified	npctable	0	_Quest9	questtable	_Name	0
verified	npctable	0	_Weapon1Index	weapontable		0
verified	partscombinetable	0	_ClassID	jobtable	_JobName	1
verified	partstable	0	_ActorFaceID	actorfacetable	_Name1	0
self_ref	partstable	0	_CombineID	partstable		0
verified	partstable	0	_SetItemID	setitemtable		0
uistring	partstable	0	_SetItemTextID	uistring	uistring.xml <message mid>	0
uistring	partyrewardtable	0	_TitleNameID	uistring	uistring.xml <message mid>	0
verified	pccaferenttable	0	_ItemID	itemtable	_NameID	1
uistring	petchattable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	petgrowthtable	0	_VehicleActorID	actortable	_StaticName	0
verified	petleveltable	0	_SkillID	skilltable	_NameID	1
verified	petmateresulttable	0	_ItemID	itemtable	_NameID	1
verified	petmatestufftable	0	_ItemID	itemtable	_NameID	1
verified	platetable	0	_ItemID	itemtable	_NameID	1
verified	playerleveltable	0	_JobID	jobtable	_JobName	1
uistring	pointuitable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
uistring	pointuitable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	potentialchangecosttable	0	_NeedItemID1	itemtable	_NameID	1
verified	potentialchangetable	0	_PotentialChangeCostGroupID	potentialchangecosttable		0
uistring	potentialtable	0	_PrefixNameID	uistring	uistring.xml <message mid>	0
verified	potentialtable	0	_SkillID	skilltable	_NameID	1
verified	presentmailgrouptable	0	_MailID	mailtable	_MailText	1
verified	proptable	0	_ClassID	jobtable	_JobName	1
verified	pverankingtable	0	_MapID	maptable	_MapNameID	1
uistring	pverankingtable	0	_MapName	uistring	uistring.xml <message mid>	0
uistring	pvpaichattable	0	_MessageID	uistring	uistring.xml <message mid>	0
verified	pvpaichattable	0	_MonsterID	monstertable	_NameID	1
uistring	pvpdefaultroomnametable	0	RoomNameUIstring	uistring	uistring.xml <message mid>	0
verified	pvpgamemodeskillsetting	0	_Class	jobtable	_JobName	1
verified	pvpgamemodeskillsetting	0	_SkillIndex1	skilltable	_NameID	1
verified	pvpgamemodeskillsetting	0	_SkillIndex2	skilltable	_NameID	1
verified	pvpgamemodeskillsetting	0	_SkillIndex3	skilltable	_NameID	1
uistring	pvpgamemodetable	0	GameModeUIString	uistring	uistring.xml <message mid>	0
uistring	pvpgamemodetable	0	HowtoWinString	uistring	uistring.xml <message mid>	0
uistring	pvpgamemodetable	0	WinCondition_UIString	uistring	uistring.xml <message mid>	0
uistring	pvpgamemodetable	0	_TooltipUIString	uistring	uistring.xml <message mid>	0
uistring	pvpmaptable	0	MapNameUIstring	uistring	uistring.xml <message mid>	0
verified	pvpmaptable	0	MapTableID	maptable	_MapNameID	1
verified	pvpmissionroomtable	0	_PvPMapTableID	pvpmaptable	MapNameUIstring	1
verified	pvprankrewardtable	0	_PVPRankID	pvpranktable	PvPRankUIString	1
self_ref	pvpranktable	0	PvPRank	pvpranktable		0
uistring	pvpranktable	0	PvPRankUIString	uistring	uistring.xml <message mid>	0
uistring	questchaptertable	0	_ChapterStringIndex	uistring	uistring.xml <message mid>	0
verified	questlevelcabrewardtable	0	_class	jobtable	_JobName	1
uistring	questremotetable	0	_JobQuestMID	uistring	uistring.xml <message mid>	0
verified	questremotetable	0	_PreQuestCondition1	questtable	_Name	0
verified	questremotetable	0	_PreQuestCondition2	questtable	_Name	0
verified	questremotetable	0	_QuestID	questtable	_Name	0
verified	questrewardtable	0	_ItemIndex1	itemtable	_NameID	1
verified	questrewardtable	0	_ItemIndex2	itemtable	_NameID	1
verified	questrewardtable	0	_ItemIndex3	itemtable	_NameID	1
verified	questrewardtable	0	_ItemIndex4	itemtable	_NameID	1
verified	questrewardtable	0	_ItemIndex5	itemtable	_NameID	1
verified	questrewardtable	0	_ItemIndex6	itemtable	_NameID	1
verified	questrewardtable	0	_MailID	mailtable	_MailText	1
verified	questrewardtable	0	_class	jobtable	_JobName	1
verified	questrewardtable	0	_questID	questtable	_Name	0
uistring	questskiptable	0	_ChapterStringIndex	uistring	uistring.xml <message mid>	0
uistring	questskiptable	0	_MemoryDescriptionIndex1	uistring	uistring.xml <message mid>	0
uistring	questskiptable	0	_MemoryDescriptionIndex2	uistring	uistring.xml <message mid>	0
uistring	questskiptable	0	_MemoryDescriptionIndex3	uistring	uistring.xml <message mid>	0
verified	questskiptable	0	_PreQuestCondition	questtable	_Name	0
verified	questskiptable	0	_class	jobtable	_JobName	1
verified	questskiptable	0	_skipAfterQuest	questtable	_Name	0
verified	questtable	0	_DailyPartyMapIndex	maptable	_MapNameID	1
verified	questtable	0	_Map	maptable	_MapNameID	1
verified	radiomsgtable	0	_ClassID	jobtable	_JobName	1
verified	recommendtable	0	_MapID	maptable	_MapNameID	1
uistring	recordtable	0	_TitleNameID	uistring	uistring.xml <message mid>	0
uistring	reputebenefit	0	_NameID	uistring	uistring.xml <message mid>	0
verified	reputetable	0	_BromideQuest1	questtable	_Name	0
uistring	reputetable	0	_BromideQuestName1	uistring	uistring.xml <message mid>	0
uistring	reputetable	0	_BromideS1	uistring	uistring.xml <message mid>	0
verified	reputetable	0	_Mission	missiontable	_TitleNameID	1
verified	reputetable	0	_NpcID	npctable	_NameID	1
verified	reputetable	0	_PlusItemID	itemtable	_NameID	1
verified	reputetable	0	_PresentID1	presenttable		0
verified	reputetable	0	_PresentMailGID1	presenttable		0
verified	reputetable	0	_QuestID	questtable	_Name	0
verified	reputetable	1	_QuestID2	questtable	_Name	0
verified	reputetable	0	_UnionID	uniontable	_UnionName	1
uistring	requestboardtable	0	_SubTitleNameID	uistring	uistring.xml <message mid>	0
uistring	requestboardtable	0	_TitleNameID	uistring	uistring.xml <message mid>	0
verified	requestreflashtable	0	_ReflashItemID1	itemtable	_NameID	1
verified	requestreflashtable	0	_ReflashItemID2	itemtable	_NameID	1
verified	resurrectiontable	0	MapID	maptable	_MapNameID	1
verified	seasonrankingdetailtable	0	_FirstClearRewardMailID	mailtable	_MailText	1
uistring	seasonrankingdetailtable	0	_FirstClearUIString	uistring	uistring.xml <message mid>	0
verified	seasonrankingdetailtable	0	_MapID	maptable	_MapNameID	1
uistring	seasonrankingdetailtable	0	_MapUIString	uistring	uistring.xml <message mid>	0
verified	seasonrankingrewardtable	0	_LimitJob	jobtable	_JobName	1
verified	seasonrankingrewardtable	0	_MailID	mailtable	_MailText	1
uistring	seasonrankingrewardtable	0	_RewardUIString	uistring	uistring.xml <message mid>	0
self_ref	secondaryskillleveltable	0	NextID	secondaryskillleveltable		0
uistring	secondaryskillleveltable	0	_SecondarySkillExplanation	uistring	uistring.xml <message mid>	0
verified	secondaryskillleveltable	0	_SecondarySkillID	secondaryskilltable	_SecondarySkillName	1
verified	setitemlinktable	0	_ItemID	itemtable	_NameID	1
verified	setitemlinktable	0	_SetItemID	setitemtable		0
uistring	setitemlinktable	0	_SetItemTextID	uistring	uistring.xml <message mid>	0
verified	setitemtable	0	_SkillID	skilltable	_NameID	1
verified	setitemtable	0	_TransformItemID	itemtable	_NameID	1
uistring	setstringidtable	0	_SetStringID	uistring	uistring.xml <message mid>	0
verified_data	sharemissionscheduletable	1	_ShareMissionID	dailymissiontable	_TitleNameID	1
uistring	shoptable	0	_TabNameID	uistring	uistring.xml <message mid>	0
verified	shoptable	0	_itemindex1	itemtable	_NameID	1
verified	shoptable	0	_itemindex11	itemtable	_NameID	1
verified	shoptable	0	_itemindex12	itemtable	_NameID	1
verified	shoptable	0	_itemindex13	itemtable	_NameID	1
verified	shoptable	0	_itemindex14	itemtable	_NameID	1
verified	shoptable	0	_itemindex16	itemtable	_NameID	1
verified	shoptable	0	_itemindex17	itemtable	_NameID	1
verified	shoptable	0	_itemindex18	itemtable	_NameID	1
verified	shoptable	0	_itemindex19	itemtable	_NameID	1
verified	shoptable	0	_itemindex2	itemtable	_NameID	1
verified	shoptable	0	_itemindex20	itemtable	_NameID	1
verified	shoptable	0	_itemindex21	itemtable	_NameID	1
verified	shoptable	0	_itemindex22	itemtable	_NameID	1
verified	shoptable	0	_itemindex23	itemtable	_NameID	1
verified	shoptable	0	_itemindex24	itemtable	_NameID	1
verified	shoptable	0	_itemindex26	itemtable	_NameID	1
verified	shoptable	0	_itemindex27	itemtable	_NameID	1
verified	shoptable	0	_itemindex28	itemtable	_NameID	1
verified	shoptable	0	_itemindex29	itemtable	_NameID	1
verified	shoptable	0	_itemindex3	itemtable	_NameID	1
verified	shoptable	0	_itemindex30	itemtable	_NameID	1
verified	shoptable	0	_itemindex31	itemtable	_NameID	1
verified	shoptable	0	_itemindex32	itemtable	_NameID	1
verified	shoptable	0	_itemindex33	itemtable	_NameID	1
verified	shoptable	0	_itemindex34	itemtable	_NameID	1
verified	shoptable	0	_itemindex36	itemtable	_NameID	1
verified	shoptable	0	_itemindex37	itemtable	_NameID	1
verified	shoptable	0	_itemindex4	itemtable	_NameID	1
verified	shoptable	0	_itemindex41	itemtable	_NameID	1
verified	shoptable	0	_itemindex42	itemtable	_NameID	1
verified	shoptable	0	_itemindex43	itemtable	_NameID	1
verified	shoptable	0	_itemindex44	itemtable	_NameID	1
verified	shoptable	0	_itemindex46	itemtable	_NameID	1
verified	shoptable	0	_itemindex47	itemtable	_NameID	1
verified	shoptable	0	_itemindex5	itemtable	_NameID	1
verified	shoptable	0	_itemindex6	itemtable	_NameID	1
verified	shoptable	0	_itemindex7	itemtable	_NameID	1
verified	shoptable	0	_itemindex8	itemtable	_NameID	1
verified	shoptable	0	_itemindex9	itemtable	_NameID	1
uistring	skillbubbledefine	0	_BubbleExplanationID	uistring	uistring.xml <message mid>	0
uistring	skillbubbledefine	0	_BubbleNameID	uistring	uistring.xml <message mid>	0
verified	skillbubbledefine	0	_JobID	jobtable	_JobName	1
verified	skillbubbledefine	0	_StateEffectID	stateeffecttable	_StaticName	0
verified	skillbubbletablepve	0	_NeedJob	jobtable	_JobName	1
verified	skillbubbletablepvp	0	_NeedJob	jobtable	_JobName	1
verified	skillenchanttable	0	_EXSkillID	skilltable	_NameID	1
verified	skillendgravitycontroltable	0	_SkillIndex	skilltable	_NameID	1
verified	skillignorecooltime	0	_IgnoreCooltimeSKillID	skilltable	_NameID	1
verified	skilljewelinfotable	0	_NeedJob	jobtable	_JobName	1
verified	skilljewelinfotable	0	_SkillGroupID	skillgrouptable		0
uistring	skillleveltable	0	_SkillExplanationID	uistring	uistring.xml <message mid>	0
verified	skillleveltable	0	_SkillIndex	skilltable	_NameID	1
verified	skillleveltable	1	_StateEffectOtherID	stateeffecttable	_StaticName	0
verified	skillleveltable	1	_StateEffectTableID	stateeffecttable	_StaticName	0
verified	skillshoptable	0	_SkillIndex1	skilltable	_NameID	1
verified	skillshoptable	0	_SkillIndex2	skilltable	_NameID	1
verified	skillshoptable	0	_SkillIndex3	skilltable	_NameID	1
verified	skillshoptable	0	_SkillIndex4	skilltable	_NameID	1
verified	skillshoptable	0	_SkillIndex5	skilltable	_NameID	1
uistring	skilltable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	skilltable	0	_NeedJob	jobtable	_JobName	1
verified	skilltable	0	_SkillGroup	skillgrouptable		0
verified	skilltable	0	_UnlockSkillBookItemID	itemtable	_NameID	1
verified	skilltreetable	0	_ParentSkillID1	skilltable	_NameID	1
verified	skilltreetable	0	_ParentSkillID2	skilltable	_NameID	1
verified	skilltreetable	0	_ParentSkillID3	skilltable	_NameID	1
verified	skilltreetable	0	_SkillConditionID	skilltable	_NameID	1
verified	skilltreetable	0	_SkillNeedJobID	jobtable	_JobName	1
verified	skilltreetable	0	_SkillTableID	skilltable	_NameID	1
verified	skilltreetable	0	_SubSkillTableID	skilltable	_NameID	1
uistring	skillvideotable	0	_SkillDescription	uistring	uistring.xml <message mid>	0
verified	skillvideotable	0	_SkillID	skilltable	_NameID	1
verified_data	stagecleardroptable	0	_DropID	itemdroptable		0
verified	stagecleardroptable	0	_Job	jobtable	_JobName	1
verified	stagedamagelimit	0	MapID	maptable	_MapNameID	1
verified	stageentertable	0	_NeedIgnoreItemID	itemtable	_NameID	1
verified	stageentertable	0	_NeedItemID	itemtable	_NameID	1
verified	stageentertable	0	_PartyNeedIgnoreItemID	itemtable	_NameID	1
verified	stageentertable	0	_ShareCountMap	maptable	_MapNameID	1
uistring	stageentertable	0	_StageGradeToolTip	uistring	uistring.xml <message mid>	0
verified	stagerewardtable	0	_AwardItem1	itemtable	_NameID	1
verified	stagerewardtable	0	_AwardItem2	itemtable	_NameID	1
verified	stagerewardtable	0	_AwardItem3	itemtable	_NameID	1
verified	stagerewardtable	0	_AwardItem4	itemtable	_NameID	1
verified	stagerewardtable	0	_AwardItem5	itemtable	_NameID	1
verified	stagerewardtable	0	_AwardItem6	itemtable	_NameID	1
self_ref	stagerewardtable	0	_DungeonID	stagerewardtable		0
verified	stagesettable	0	_MapIndex1	maptable	_MapNameID	1
verified	stagesettable	0	_MapIndex2	maptable	_MapNameID	1
verified	stagesettable	0	_MapIndex3	maptable	_MapNameID	1
verified	stagesettable	0	_MapIndex4	maptable	_MapNameID	1
verified	stagesettable	0	_MapIndex5	maptable	_MapNameID	1
uistring	stagesettable	0	_Title	uistring	uistring.xml <message mid>	0
verified	stateseasonconditiontable	0	_MapID	maptable	_MapNameID	1
verified	stateseasonconditiontable	1	_skillID	skilltable	_NameID	1
verified	summonskilltable	0	_SkillIndex	skilltable	_NameID	1
verified	switchablestatetable	0	_MapID	maptable	_MapNameID	1
uistring	symbolitemtable	0	_NameID	uistring	uistring.xml <message mid>	0
uistring	talismanslottable	0	_Description	uistring	uistring.xml <message mid>	0
verified	talismanslottable	0	_item	itemtable	_NameID	1
uistring	talismantable	0	_Description	uistring	uistring.xml <message mid>	0
verified	targetitemgrouptable	0	_ItemID	itemtable	_NameID	1
uistring	timeeventtable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
verified	timeeventtable	0	_MailID	mailtable	_MailText	1
uistring	timeeventtable	0	_NameID	uistring	uistring.xml <message mid>	0
verified	titletable	0	_MapID	maptable	_MapNameID	1
verified	titletable	0	_PropID	proptable	_Name	0
uistring	todaytooltiptable	0	_ToolTip	uistring	uistring.xml <message mid>	0
verified	totallevelskill	0	_SkillTableID	skilltable	_NameID	1
uistring	trophytable	0	_DescriptionID	uistring	uistring.xml <message mid>	0
uistring	trophytable	0	_NameID	uistring	uistring.xml <message mid>	0
uistring	typingtable	0	_UIString	uistring	uistring.xml <message mid>	0
uistring	uniontable	0	_TabNameID	uistring	uistring.xml <message mid>	0
uistring	uniontable	0	_UnionName	uistring	uistring.xml <message mid>	0
verified	vehiclemixprobtable	0	_ResultVehicle	vehicletable		0
verified	vehiclemixtable	0	_ResultVehicle	vehicletable		0
uistring	vehiclepartstable	0	_SetItemTextID	uistring	uistring.xml <message mid>	0
verified	vehicletable	0	_CameraOffset	cameraoffsettable		0
verified	vehicletable	0	_HidePartsID	hidepartstable		0
verified	vehicletable	0	_VehicleActorID	actortable	_StaticName	0
verified	vehicletable	1	_VehicleClassID	jobtable	_JobName	1
verified	villageallowedskilltable	0	_villageAllowedSkill	skilltable	_NameID	1
uistring	vipbenefittable	0	_StringID	uistring	uistring.xml <message mid>	0
uistring	vipclasstable	0	_VipNameID	uistring	uistring.xml <message mid>	0
uistring	vipgradetable	0	_VipNameID	uistring	uistring.xml <message mid>	0
uistring	viprewardtable	0	_StringID	uistring	uistring.xml <message mid>	0
uistring	vvipclasstable	0	_VvipNameID	uistring	uistring.xml <message mid>	0
verified	warptable	0	MapID	maptable	_MapNameID	1
verified	warptable	0	NPCID	npctable	_NameID	1
uistring	warptable	0	_GateName	uistring	uistring.xml <message mid>	0
uistring	warptable	0	_NPCName	uistring	uistring.xml <message mid>	0
verified	weapontable	0	_SetItemID	setitemtable		0
uistring	weapontable	0	_SetItemTextID	uistring	uistring.xml <message mid>	0
uistring	wonderpointgrade	0	_DescriptionID	uistring	uistring.xml <message mid>	0
uistring	wonderpointgrade	0	_GradeNameID	uistring	uistring.xml <message mid>	0
uistring	wonderpointgrade	0	_RewardNameID	uistring	uistring.xml <message mid>	0
verified	worldmapwarptable	0	_MapID	maptable	_MapNameID	1
uistring	worldmapwarptable	0	_SubCategoryMID	uistring	uistring.xml <message mid>	0
)DNTTSV";

} // namespace dnt::detail
