# 附录 · 90 张表的五目录对照

[覆盖矩阵](YSX_CORE_COVERAGE.md) · [缺口](YSX_CORE_GAPS.md) · [规划](YSX_CORE_PLAN.md)

每行对应 script.p3a 的一个表名。分组是建议调查方向，依据名称和子表头，未断言字段语义。子表后数字依次为记录数 × 记录字节数，取自本机解包表头。五目录同名表的子表顺序、名字、步长和记录数一致。仅核对归档路径和本地提取表头，未对归档正文做全量比对。


“有限”指候选源码具有专用生成或合并逻辑，范围见矩阵。“—”仅表示未见专用记录合并器，保留文件覆盖、工具读取或其他专用用途。

|组|原版文件|记录处理|子表与规模|
|---|---|---|---|
|C1|t_item.tbl|有限|ItemTableData 1179×176|
|C1|t_name.tbl|有限|SNameTable 554×96|
|C1|t_status.tbl|有限|Status 251×392|
|C2|t_breakobj_dropitem.tbl|—|DropItemTable 163×96|
|C2|t_coin.tbl|—|CoinTable 9×80|
|C2|t_feast.tbl|—|FeastEffectData 21×16、FeastFoodData 9×60|
|C2|t_gacha.tbl|—|GachaData 16×68、GachaItem 64×4|
|C2|t_recapture_infinity_reward.tbl|—|InfinityReward 5×72|
|C2|t_recipe.tbl|—|RecipeTableData 1081×60|
|C2|t_shop.tbl|—|ShopInfo 74×32、ProductInfo 1844×96、ShopNameInfo 32×24|
|C2|t_tbox.tbl|—|TBoxParam 860×72|
|C2|t_time_attack_item.tbl|—|TimeAttackItem 99×24|
|C3|t_condition.tbl|—|ConditionTable 7×96、CookConditionTable 17×36|
|C3|t_enemy_level.tbl|—|EnemyLevel 126×56|
|C3|t_mana_action_level_up.tbl|—|ManaActionLvUp 20×128|
|C3|t_mana_sense.tbl|—|ManaSenseTable 17×56|
|C3|t_skill.tbl|—|SSkillTable 71×168|
|C3|t_skill_tree_link_bonus.tbl|—|LinkBonusTableData 40×120|
|C3|t_trans_monster.tbl|—|TransMonster 80×64、TransMonsterOutbreak 21×8、EnemyAura 5×104|
|C3|t_xattack.tbl|—|XAttack 8×136|
|C3|t_xcombo.tbl|—|XCombo 37×136|
|C3|t_xskill.tbl|—|XSkill 0×56|
|C4|t_active_voice.tbl|—|ActiveVoiceTable 1212×72|
|C4|t_bgm.tbl|—|SBGMTable 108×64|
|C4|t_dialogue.tbl|—|DialogueTable 13740×104|
|C4|t_se.tbl|—|SETable 3493×80|
|H1|t_ani_param.tbl|—|AniParamPos 34×40|
|H1|t_costume.tbl|—|CostumeTable 25×24、CostumeAttachTable 241×80、CostumeMaterialTable 152×24、CostumeUIFaceTable 6×48|
|H1|t_dye.tbl|—|DyeTable 29×176|
|H1|t_face_anime.tbl|—|FaceAnimeData 29×24、EyePresetData 27×6、EyeScaleData 2×8、MouthPatternMap 36×4、EyeDirPatternNameData 10×16、EyeLidsPatternNameData 10×16、EyeBrowsPatternNameData 10×16、MouthPatternNameData 25×16、EyeBallSizePatternNameData 2×16、FaceTexturePatternNameData 6×16、EyeHighlightPatternNameData 2×16、EyePresetPatternNameData 27×16|
|H1|t_footprint.tbl|—|FootPrintTable 383×152|
|H1|t_mascot.tbl|—|MascotTable 143×24|
|L1|t_announce_msg.tbl|—|AnnounceMsgTable 5×40|
|L1|t_help.tbl|—|HelpPage 154×64、HelpIconList 195×24、HelpImageList 147×48|
|L1|t_text.tbl|—|TextTableData 934×16|
|L1|t_tips.tbl|—|TipsTable 339×96|
|U1|t_key_config_menu.tbl|—|KeyConfigData 45×56|
|U1|t_setting_menu.tbl|—|SettingMenuData 80×272|
|W1|t_event.tbl|有限|EventGroupData 26×16、EventSubGroupData 71×16、EventTable 1033×176|
|W1|t_map_info.tbl|有限|MapInfoTable 149×12、MapSeaTable 11×32、MapIslandTable 51×72、MapAreaTable 155×104|
|W2|t_fast_travel.tbl|—|FastTravelTable 150×136|
|W2|t_locator.tbl|—|SLocatorTable 6×56|
|W2|t_lookpoint.tbl|—|LookPointTable 84×88|
|W2|t_map_add_parts.tbl|—|MapAddPartsTable 49×64|
|W2|t_map_brkobj_mana.tbl|—|MapBrkObjMana 275×32|
|W2|t_map_circle.tbl|—|MapCircleTable 43×24|
|W2|t_map_icon.tbl|—|MapIconTable 36×24|
|W2|t_map_parts.tbl|—|MapPartsTable 18×48|
|W2|t_map_scene_actor.tbl|—|MapSceneActorInfo 49772×80|
|W2|t_map_ship_icon.tbl|—|MapShipIconTable 39×12|
|W2|t_map_unseal.tbl|—|MapUnsealTable 2×24|
|W2|t_marker.tbl|—|MarkerTable 1049×56|
|W2|t_marker_id.tbl|—|MarkerTiming 901×40|
|W2|t_scene_info.tbl|—|SSceneInfoTable 468×88|
|W2|t_stopper.tbl|—|StopperTable 300×56|
|W2|t_template_scene.tbl|—|TemplateSceneTable 6×8|
|W2|t_treasure_map.tbl|—|TreasureMapTable 17×24|
|W3|t_adventure_log.tbl|—|AdvLogCategoryTab 12×24、AdvLogMainStory 12×40、AdvLogCooking 11×12、AdvLogRecord 129×72|
|W3|t_character_lib.tbl|—|CharaLibCategory 3×16、CharaLibData 36×232|
|W3|t_event_notice.tbl|—|EventNoticeTable 3×40|
|W3|t_fugil_letter.tbl|—|FugilLetterData 26×88|
|W3|t_mission.tbl|—|StoryMissionTable 142×40、RecaptureIslandMissionTable 6×16|
|W3|t_mission_slate.tbl|—|MissionSlate 15×80、MissionSlateMission 14×24|
|W3|t_monster_lib.tbl|—|MonsLibData 171×56|
|W3|t_quest.tbl|—|QuestTitle 40×152、QuestText 195×32|
|W3|t_research.tbl|—|ResearchCategory 9×16、ResearchName 13×24、ResearchData 13×136|
|W3|t_rune_stone.tbl|—|RuneStoneData 17×64|
|W3|t_talk.tbl|—|TalkTable 2×16|
|W3|t_topic.tbl|—|TopicfaceData 14×6、TopicTableData 66×104|
|W4|t_abordage.tbl|—|AbordageGroupTable 90×40、AbordageIDTable 90×16、AbordageSpawnSeaTable 29×48、AbordageSpawnDeckTable 87×72、AbordageSpawnTboxTable 90×16|
|W4|t_recapture_island.tbl|—|RecaptureIslandInfoTable 15×112、RecaptureIslandMissionLevelTable 4×12、RecaptureIslandMissionTypeTable 10×64、RecaptureIslandMissionTable 30×12、ShipTensionLevelBonusTable 10×40、RecaptureIslandSkillTable 41×144、RecaptureIslandSkillParamBuffTable 86×56、RecaptureIslandSkillVoiceTable 41×28、RecaptureIslandEmitEnemyShipTable 47×40|
|W4|t_ship_bullet.tbl|—|ShipBulletTable 18×96|
|W4|t_ship_enemy_spawn.tbl|—|ShipEnemySpawnTable 12×72|
|W4|t_ship_notice.tbl|—|ShipNoticeTopData 6×56、ShipNoticeData 35×80|
|W4|t_ship_power_up_plan.tbl|—|ShipPowerUpPlan 168×304|
|W4|t_ship_talk.tbl|—|ShipTalkTitleTable 59×8、ShipTalkTable 448×64|
|W5|t_arena.tbl|—|ArenaStage 69×184、ArenaStageTab 3×16、ArenaWaveEnemy 261×136|
|W5|t_challenge_dungeon.tbl|—|ChallengeDungeonStage 1×64、ChallengeDungeonTBox 8×264|
|W5|t_manaride_game.tbl|—|ManaRideStage 16×176、ManaRideStageTab 3×16|
|W5|t_minigame_fishing.tbl|—|FishingEventParam 2×56、FishingActionParam 4×24、FishParam 41×96、EtcItemParam 2×48、FishingSpot 142×208|
|W5|t_time_attack.tbl|—|TimeAttackData 25×104|
|X1|t_achievement.tbl|—|AchievementTable 55×32|
|X1|t_constant_value.tbl|—|ConstantValueI 133×16、ConstantValueF 396×16、ConstantValueS 72×16|
|X1|t_debug_balancetest.tbl|—|BalanceTestGroup 16×16、BalanceTestData 198×112、BalanceTestGetItem 119×20、BalanceTestSkill 70×12、BalanceTestManaSeedSet 130×24|
|X1|t_debug_mapjump.tbl|—|SDebugMapJumpTable 266×56|
|X1|t_dlc.tbl|—|DLCTable 75×64|
|X1|t_inc.tbl|—|IncValueI 32061×16、IncValueF 395×16、IncValueS 7114×16|
|X1|t_mosaic.tbl|—|MosaicData 1×56|
|X1|t_status_base_define.tbl|—|StatusBaseDefine 7×252|
|X1|t_uds.tbl|—|UDSActivityData 12×16|
