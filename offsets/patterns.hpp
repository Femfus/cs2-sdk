// GameOverlayRenderer64.dll (steam)
#define PRESENT_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 56 57 41 54 41 56 41 57 48 83 EC ? 41 8B F0"

// rendersystemdx11.dll
#define CREATESWAPCHAIN_PATTERN "44 88 4C 24 ? 55 53"

// client.dll
#define CREATEMOVE_PATTERN "48 8B C4 4C 89 40 ? 48 89 48 ? 55 53 57"
#define OVERRIDEVIEW_PATTERN "40 53 57 48 83 EC ? 48 8B FA E8"
#define DRAWSCOPEOVERLAY_PATTERN "48 8B C4 53 57 48 83 EC ? 48 8B FA"
#define DRAWLEGS_PATTERN "4C 8B DC 55 53 56 57 41 56"
#define VALIDATEINPUT_PATTERN "40 53 48 83 EC ? 48 8B D9 E8 ? ? ? ? 33 C0 C6 83 ? ? ? ? 00 48 C7 83"
#define GETVIEWANGLES_PATTERN "4C 8B C1 85 D2 74 ? 48 8D 05"
#define SETVIEWANGLES_PATTERN "85 D2 75 ? 48 63 81"
#define DRAWSMOKEVERTEX_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 41 56 41 57 48 83 EC ? 48 8B 9C 24 ? ? ? ? 4D 8B F8"
#define GETCHATOBJECT_PATTERN "48 8B 05 ? ? ? ? C3 ? ? ? ? ? ? ? ? 48 89 5C 24 ? 57 48 83 EC ? 48 8B 1D"
#define SENDCHATMESSAGE_PATTERN "4C 89 44 24 ? 4C 89 4C 24 ? 53 B8"
#define REGENERATEWEAPONSKINS_PATTERN "48 83 EC ? E8 ? ? ? ? 48 85 C0 0F 84 ? ? ? ? 48 8B 10"
#define LEVELINIT_PATTERN "48 89 74 24 ? 57 48 83 EC ? 48 8B 0D ? ? ? ? 48 8B FA"
#define LEVELSHUTDOWN_PATTERN "48 83 EC ? 48 8B 0D ? ? ? ? 48 8D 15 ? ? ? ? 45 33 C9 45 33 C0 ? ? ? FF 50 ? 48 85 C0 74 ? 48 8B 0D ? ? ? ? 48 8B D0 ? ? ? 41 FF 50 ? 48 83 C4"
#define FLASHOVERLAY_PATTERN "85 D2 0F 88 ? ? ? ? 48 89 4C 24 ? 55 56"
#define TRACESHAPE_PATTERN "48 89 54 24 ? 48 89 4C 24 ? 55 53 56 57 41 54 41 56 41 57 48 8D AC 24 ? ? ? ? B8"
#define CHANGEMODEL_PATTERN "40 53 48 83 EC ? 48 8B D9 4C 8B C2 48 8B 0D ? ? ? ? 48 8D 54 24"
#define FRAMESTAGENOTIFY_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 57 48 83 EC ? 48 8B F9 33 ED 48 8B 89"
#define ONADDENTITY_PATTERN "48 89 74 24 ? 57 48 83 EC ? 41 B9 ? ? ? ? 41 8B C0 41 23 C1 48 8B F2 41 83 F8 ? 48 8B F9 44 0F 45 C8 41 81 F9 ? ? ? ? 73 ? FF 81"
#define ONREMOVEENTITY_PATTERN "48 89 74 24 ? 57 48 83 EC ? 41 B9 ? ? ? ? 41 8B C0 41 23 C1 48 8B F2 41 83 F8 ? 48 8B F9 44 0F 45 C8 41 81 F9 ? ? ? ? 73 ? FF 89"
#define UPDATEGLOBALVARS_PATTERN "48 8B 0D ? ? ? ? 4C 8D 05 ? ? ? ? 48 85 D2"
#define FORCEBUTTONSDOWN_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 57 48 81 EC ? ? ? ? 48 83 79 ? 00"
#define DRAWCROSSHAIR_PATTERN "48 89 5C 24 ? 57 48 83 EC ? 48 8B D9 E8 ? ? ? ? 48 85 C0"
#define UPDATEPOSTPROCESSING_PATTERN "48 85 D2 0F 84 ? ? ? ? 48 89 5C 24 ? 57 48 83 EC ? ? ? 00 48 8B DA 48 8B F9 0F 84 ? ? ? ? 48 8D 15"
#define UPDATESKYBOX_PATTERN "48 89 5C 24 ? 57 48 83 EC ? 48 8B F9 E8 ? ? ? ? 48 8B 47"
#define EQUIPITEMINLOADOUT_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 89 54 24 ? 57 41 54 41 55 41 56 41 57 48 83 EC ? 0F B7 FA"
#define COMPUTERANDOMSEED_PATTERN "48 89 5C 24 ? 57 48 81 EC ? ? ? ? ? ? ? ? 48 8D 8C 24"
#define SETTYPEKV3_PATTERN "40 53 48 83 EC ? 80 FA"
#define DRAWTEAMINTRO_PATTERN "48 83 EC ? ? ? ? ? 44 38 89"
#define SHOWMESSAGEBOX_PATTERN "44 88 4C 24 ? 53 41 56"
#define SETPLAYERREADY_PATTERN "40 53 48 83 EC ? 48 8B DA 48 8D 15 ? ? ? ? 48 8B CB FF 15"
#define CREATEPARTICLEEFFECT_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? F3 0F 10 1D ? ? ? ? 41 8B F8 8B DA 4C 8D 05"
#define UNKNOWNPARTICLEFUNCTION_PATTERN "40 56 48 83 EC ? 41 8B F0"
#define CACHEPARTICLEEFFECT_PATTERN "4C 8B DC 53 48 81 EC ? ? ? ? F2 0F 10 05"
#define GETPARTICLEMANAGER_PATTERN "48 8B 05 ? ? ? ? C3 ? ? ? ? ? ? ? ? 48 89 5C 24 ? 57 B8"
#define SETMESHGROUPMASK_PATTERN "40 53 48 83 EC ? ? ? ? 48 8B D9 4C 39 81"
#define GAMETRACEMANAGER_PATTERN "48 8B 0D ? ? ? ? ? ? ? ? 48 03 F6" // 0x3, 0x7
#define INITTRACEDATA_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8D 79 ? 33 F6 C7 47"
#define INITTRACEINFO_PATTERN "40 55 41 55 41 57 48 83 EC"
#define INITFILTER_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 0F B6 41 ? 33 FF 24"
#define CREATETRACE_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 41 56 41 57 48 83 EC ? ? ? ? ? 4D 8D 71"
#define GETTRACEINFO_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 81 EC ? ? ? ? 48 8B E9 0F 29 74 24"
#define HANDLEBULLETPENETRATION_PATTERN "48 8B C4 44 89 48 ? 48 89 50 ? 48 89 48 ? 55 57"
#define GETENTITYBYINDEX_PATTERN "4C 8D 49 ? 81 FA"
#define GETLOCALPAWN_PATTERN "48 83 EC ? 83 F9 ? 75 ? 48 8B 0D ? ? ? ? 48 8D 54 24 ? ? ? ? FF 90 ? ? ? ? ? ? 48 63 C1 4C 8D 05"
#define GETLOCALCONTROLLER_PATTERN "48 83 EC ? 83 F9 ? 75 ? 48 8B 0D ? ? ? ? 48 8D 54 24 ? ? ? ? FF 90 ? ? ? ? ? ? 48 63 C1 48 8D 0D ? ? ? ? ? ? ? ? 48 83 C4 ? C3 ? ? ? ? ? ? ? ? ? ? ? ? ? 48 83 EC ? 83 F9"
#define REPORTHIT_PATTERN "40 53 48 83 EC ? 48 8D 05 ? ? ? ? 48 8D 59 ? ? ? ? ? ? ? 74 ? 48 8B CB E8 ? ? ? ? ? ? ? 0F B6 C1 ? ? A8 ? 74 ? 48 8D 59 ? 48 85 DB 74 ? 48 8B CB E8 ? ? ? ? BA ? ? ? ? 48 8B CB 48 83 C4 ? 5B E9 ? ? ? ? 48 83 C4 ? 5B C3 ? ? ? ? ? ? ? ? ? ? 48 89 5C 24 ? 57 48 83 EC ? 48 8D 05 ? ? ? ? 48 8B F9 ? ? ? F6 41 ? ? 74 ? 48 83 C1 ? E8 ? ? ? ? EB ? 48 8B 41 ? 48 83 E0 ? 48 85 C0 75 ? 48 8D 4F ? E8 ? ? ? ? 48 8D 4F ? E8 ? ? ? ? 48 8B 5F ? 0F B6 C3 ? ? A8 ? 74 ? 48 83 C3 ? 74 ? 48 8B CB E8 ? ? ? ? BA ? ? ? ? 48 8B CB E8 ? ? ? ? 48 8B 5C 24 ? 48 83 C4 ? 5F C3 ? ? ? ? ? ? 48 89 5C 24 ? 57 48 83 EC ? 48 8D 05 ? ? ? ? 48 8B D9"
#define RENDERDECALS_PATTERN "44 88 4C 24 ? 55 53 41 54"
#define SETUPMAPINFO_PATTERN "48 8B C4 48 89 58 ? 48 89 68 ? 48 89 70 ? 57 48 81 EC ? ? ? ? 0F 29 70 ? 48 8B EA 0F 29 78 ? 45 33 C0"
#define GETINACCURACY_PATTERN "48 89 5C 24 ? 55 56 57 48 81 EC ? ? ? ? 44 0F 29 84 24"
#define MATCHFOUNDHANDLER_PATTERN "48 83 EC ? 48 8B 0D ? ? ? ? 48 85 C9 74 ? ? ? ? 48 89 7C 24"
#define PANORAMAEVENT_PATTERN "40 56 57 41 57 48 83 EC ? 48 8B 3D ? ? ? ? 4D 85 C0"
#define FINDHUDELEMENT_PATTERN "40 53 48 83 EC ? 48 8B 05 ? ? ? ? 48 8B D9 48 85 C0 74 ? 48 89 5C 24"
#define EMITPANORAMASOUND_PATTERN "40 53 48 81 EC ? ? ? ? ? ? ? 48 8B 05"
#define ISDEMOORHLTV_PATTERN "48 83 EC ? 48 8B 0D ? ? ? ? ? ? ? FF 90 ? ? ? ? 84 C0 75 ? 38 05"
#define GETMAPBSPNAME_PATTERN "48 8B 0D ? ? ? ? ? ? ? 48 FF A0 ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? 48 89 5C 24 ? 57 48 83 EC ? 41 8B D8"
#define GETPLAYERMODEL_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA FF 15 ? ? ? ? 48 8B 1D ? ? ? ? 33 C9 48 8B F0 33 FF 8B 5B ? 0F 1F 80 ? ? ? ? 3B CB 74 ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88 ? ? ? ? C1 E9 ? F6 C1 ? 74 ? 48 63 C7 EB ? 48 8B C8 E8 ? ? ? ? 48 3B C6 74 ? 8D 4F ? 8B F9 EB ? BF ? ? ? ? 8B CF E8 ? ? ? ? 48 8B D8 48 85 C0 74 ? 48 8B C8 E8 ? ? ? ? 48 85 C0 48 0F 45 D8 48 8B CB E8 ? ? ? ? 0F B7 D8 E8 ? ? ? ? 8B D3 45 33 C0 48 8B C8 E8 ? ? ? ? 48 8B D8"
#define GETGAMEMODENAME_PATTERN "48 83 EC ? 48 8B 0D ? ? ? ? ? ? ? FF 90 ? ? ? ? 48 85 C0 74 ? 48 8B 0D ? ? ? ? ? ? ? 4C 8B 42"
#define GETMAPNAME_PATTERN "48 83 EC ? 48 8B 0D ? ? ? ? ? ? ? FF 90 ? ? ? ? 48 8B C8 48 83 C4"
#define GETSERVERNAME_PATTERN "40 53 48 83 EC ? 48 8B D9 48 8B 0D ? ? ? ? 48 85 C9 74 ? E8 ? ? ? ? 48 85 C0"
#define ISLOCALPLAYERWATCHINGOWNDEMO_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B 0D"
#define ISOVERWATCH_PATTERN "48 83 EC ? E8 ? ? ? ? 0F B6 80"
#define SUBMITCOMMENDATION_PATTERN "48 89 74 24 ? 55 57 41 56 48 8D 6C 24 ? 48 81 EC ? ? ? ? 48 8B CA"
#define SUBMITPLAYERREPORT_PATTERN "48 89 5C 24 ? 56 48 83 EC ? 48 8B CA"
#define SHOULDSHOWHUDELEMENTS_PATTERN "48 83 EC ? 48 8B 0D ? ? ? ? 48 85 C9 74 ? E8 ? ? ? ? 84 C0 74"
#define GETPLAYERTEAMNAME_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA 48 8B EA"
#define ISLATCHED_PATTERN "0F B6 81 ? ? ? ? C3 ? ? ? ? ? ? ? ? 48 83 EC ? 33 C9"
#define DRAWOVERHEAD_PATTERN "40 53 48 83 EC ? 48 8B D9 83 FA ? 75"
#define CALCULATEWORLDSPACEBONES_PATTERN "48 89 4C 24 ? 55 53 56 57 41 54 41 55 41 56 41 57 B8 ? ? ? ? E8 ? ? ? ? 48 2B E0 48 8D 6C 24 ? 48 8B 81"
#define CREATENEWSUBTICKMOVESTEP_PATTERN "48 89 5C 24 ? 57 48 83 EC ? 33 DB 48 8B F9 48 85 C9 75 ? B9 ? ? ? ? E8 ? ? ? ? 48 85 C0 74 ? 45 33 C0 33 D2 48 8B C8 E8 ? ? ? ? 48 8B D8 48 8B C3 48 8B 5C 24 ? 48 83 C4 ? 5F C3 4C 8D 05 ? ? ? ? BA ? ? ? ? E8 ? ? ? ? 45 33 C0 48 8B D7 48 8B C8 E8 ? ? ? ? 48 8B 5C 24 ? 48 83 C4 ? 5F C3 ? ? ? ? ? 48 89 5C 24 ? 57 48 83 EC ? 33 FF 48 8B D9 48 85 C9 75 ? B9 ? ? ? ? E8 ? ? ? ? 48 85 C0 74 ? 48 89 78 ? EB ? 48 8B C7 48 8B 5C 24 ? 48 83 C4 ? 5F C3 4C 8D 05 ? ? ? ? BA ? ? ? ? E8 ? ? ? ? 48 89 58 ? 48 8B 5C 24 ? 48 8D 0D ? ? ? ? ? ? ? 33 C9 48 89 48 ? 48 89 78 ? 48 83 C4 ? 5F C3 ? ? ? ? ? 48 89 5C 24 ? 56"
#define SHUTDOWN_PATTERN "48 8B C4 48 81 EC ? ? ? ? 8B 0D"
#define GETSOCACHE_PATTERN "48 89 5C 24 ? 57 48 83 EC ? 4C 8B 52"
#define SETATTRIBUTE_PATTERN "48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC ? 66 0F 6E CA 49 8B F0 66 0F 70 C9 00 8B EA 48 8B F9 45 33 C9 48 8B C1 66 66 0F 1F 84 00 ? ? ? ? 66 0F 6F C1 4C 8D 15 ? ? ? ? ? ? ? ? 0F 50 C8 85 C9 75 ? 41 FF C1 48 83 C0 ? 41 83 F9 ? 72 ? 48 8B 87 ? ? ? ? 48 85 C0 74 ? 90 48 8D 48 ? 33 D2 66 66 0F 1F 84 00 ? ? ? ? 66 0F 6F C1 ? ? ? ? 44 0F 50 C0 45 85 C0 75 ? FF C2 48 83 C1 ? 83 FA ? 72 ? EB ? 48 63 C1 ? ? ? ? ? ? ? ? 83 F9 ? 73 ? 83 F9 ? 74 ? 48 63 C9 48 83 C1 ? 48 C1 E1 ? 48 03 CF E9 ? ? ? ? 49 63 C8 ? ? ? ? ? ? ? ? 41 83 F8 ? 73 ? 41 83 F8 ? 75 ? ? ? ? 48 85 C0 75 ? 33 C9 48 8B C7 66 0F 1F 44 00 ? 0F 57 C0 ? ? ? ? 0F 50 D0 85 D2 75 ? FF C1 48 83 C0 ? 83 F9 ? 72 ? 48 8B 87 ? ? ? ? 48 85 C0 0F 84 ? ? ? ? 0F 1F 80 ? ? ? ? 48 8D 48 ? 33 D2 66 66 0F 1F 84 00 ? ? ? ? 0F 57 C0 ? ? ? ? 44 0F 50 C0 45 85 C0 75 ? FF C2 48 83 C1 ? 83 FA ? 72 ? EB ? 49 63 C8 48 83 C1 ? 48 C1 E1 ? 48 03 C8 E9 ? ? ? ? 48 63 C2 ? ? ? ? ? ? ? 83 FA ? 73 ? 83 FA ? 74 ? 48 63 C2 48 8D 48 ? 48 C1 E1 ? ? ? ? ? 48 03 CF EB ? 49 63 C8 ? ? ? ? ? ? ? ? 41 83 F8 ? 73 ? 41 83 F8 ? 75 ? ? ? ? 48 85 C0 0F 85 ? ? ? ? B9 ? ? ? ? 48 89 5C 24 ? E8 ? ? ? ? 48 8B D8 48 85 C0 74 ? 48 8D 48 ? E8 ? ? ? ? EB ? 49 63 C8 48 8D 51 ? 48 83 C1 ? 48 C1 E1 ? ? ? ? ? 48 03 C8 EB ? 33 DB 48 8B 87 ? ? ? ? 48 8D 53 ? ? ? ? 48 8D 4B ? 48 89 9F ? ? ? ? 48 8B 5C 24 ? ? ? ? ? ? 48 8B 6C 24 ? 48 8B 74 24 ? ? ? ? 48 83 C4 ? 5F C3 ? ? ? 85 D2"
// skin changer (features/Skins.hpp); each matched exactly once in build 2000951 client.dll
// except GETECONITEMSYSTEM (two identical getters: Skins tries every match)
#define REGENERATEWEAPONSKIN_PATTERN "48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 56 41 57 48 83 EC 20 44 0F B6 F2 48 8B F9 E8 ? ? ? ? 45 33 FF"
#define UPDATESUBCLASS_PATTERN "4C 8B DC 53 48 81 EC ? ? ? ? 48 8B 41"
#define SETMESHGROUPMASKVALUE_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8D 99 ? ? ? ? 48 8B 71"
// CAttributeList::SetOrAddAttributeValueByName(list, const char* name, float value) (client+0x11A2E20
// in build 2000951): the game's own attribute setter (updates the value in place, or appends a
// CEconItemAttribute through CUtlVector::AddToTail with the game's allocator, constructor and
// network-change notify). The pattern runs through the lookup loop on purpose, so a match also
// confirms the layout we rely on: count at list+0x08, elements at list+0x10, stride 0x48,
// definition index at +0x30, m_bSetBonus at +0x40.
#define SETORADDATTRIBUTEBYNAME_PATTERN "48 89 5C 24 08 48 89 74 24 10 55 57 41 55 41 56 41 57 48 8B EC 48 81 EC ? ? ? ? 48 8B 1D ? ? ? ? 4C 8D 35 ? ? ? ? 45 33 FF 0F 29 74 24 ? 48 8D 35 ? ? ? ? 0F 28 F2 48 8B FA 4C 8B E9 48 85 DB 75 ? B9 10 00 00 00 E8 ? ? ? ? 48 8B D8 48 85 C0 74 ? B9 ? ? ? ? 4C 89 30 4C 89 78 08 E8 ? ? ? ? 48 85 C0 74 ? 48 8B C8 E8 ? ? ? ? 48 89 43 08 48 89 33 EB ? 49 8B C7 48 89 33 48 89 43 08 EB ? 49 8B DF 48 89 1D ? ? ? ? 48 8B 4B 08 48 8B D7 E8 ? ? ? ? 4C 8B F0 48 85 C0 0F 84 ? ? ? ? 49 63 45 08 85 C0 7E ? 33 F6 4C 8B F8 33 DB 0F 1F 00 49 8B 7D 10 80 7C 3B 40 00 75 ? 49 8B 06 49 8B CE FF 10 66 39 44 3B 30 0F 84 ? ? ? ? 48 FF C6 48 83 C3 48"
// C_EconItemView::SetOrAddAttributeValueByName(view, name, value) (client+0x11A31F0): add
// m_AttributeList, call the list setter above, then tail-jump to the view's attribute-cache reset.
// Skins checks that the call target is the list setter and the added offset is m_AttributeList.
#define ITEMVIEWSETATTRIBUTE_PATTERN "40 53 48 83 EC 20 48 8B D9 48 81 C1 ? ? ? ? E8 ? ? ? ? 48 8B CB 48 83 C4 20 5B E9"
#define GETECONITEMSYSTEM_PATTERN "48 83 EC 28 48 8B 05 ? ? ? ? 48 85 C0 0F 85 ? ? ? ? 48 89 5C 24 30 B9 10 00 00 00 48 89 7C 24 20 E8 ? ? ? ? 33 FF 48 8B D8 48 85 C0"
// The game's own weapon skin refresh (inner loop of its "regenerate all weapon skins", client+0x829F36
// in build 2000951), unique there:
//   lea rcx,[rdi+IHasAttributes(0x1268)]; call [vt+0x18] (-> C_AttributeContainer)
//   lea rcx,[rdi+CCompositeMaterialOwner(0x610)] (disp32 at +16); mov dl,1; call RegenerateWeaponSkin (E8 at +25)
//   lea rcx,[container+m_Item(0x50)] (disp8 at +33); call <item-view bool> (E8 at +34)
//   movzx r9d,al; [rsp+20h]=0; xor r8d,r8d; lea rdx,[container+m_Item]; mov rcx,rdi; call BuildWeaponComposite (E8 at +58)
// So RegenerateWeaponSkin takes the entity's CCompositeMaterialOwner base (entity+0x610), not the
// entity, and the paint is only rebuilt by the second call: (weapon, &m_Item, false, bool, nullptr).
#define WEAPONSKINREFRESH_PATTERN "48 8D 8F ? ? ? ? 48 8B 01 FF 50 18 48 8D 8F ? ? ? ? B2 01 48 8B D8 E8 ? ? ? ? 48 8D 4B ? E8 ? ? ? ? 44 0F B6 C8 48 89 74 24 20 45 33 C0 48 8D 53 ? 48 8B CF E8"
// C_CSPlayerPawn client think: lea rcx,[pawn+X]; call <glove manager> (client+0xC63AA4 in build
// 2000951, X = 0x15F8). The manager rebuilds the C_WorldModelGloves entity when
// m_bNeedToReApplyGloves is set; its handle is the first dword at pawn+X, and the HUD arms
// (C_CS2HudModelArms::UpdateAndSetupView) bonemerge a first-person copy of that entity. Read only
// (diagnostic metric skins_glove_world).
#define GLOVEMANAGER_PATTERN "48 8D 8B ? ? ? ? E8 ? ? ? ? 48 8B CB E8 ? ? ? ? 48 8B B3 ? ? ? ? 4C 8B B4 24"
// Pawn glove bodygroup (build 2000951, both called by the glove manager above; Skins checks that):
//   DefaultGlovesShown(pawn) (client+0x789210): true when the pawn model's "first_or_third_person"
//   bodygroup (token 0x3C74EB85 = MurmurHash2 of that name) is on "thirdperson_default" or
//   "firstperson_default". The manager removes its C_WorldModelGloves on every think where this is
//   true and m_bNeedToReApplyGloves is not set.
//   SetGloveBodygroup(pawn, bool showDefault) (client+0x795F60): false switches a *_default choice to
//   the matching *_hide_default_gloves one, true switches back. The manager itself only hides after
//   spawning the gloves when pawn vfunc +0xAC8 is true, which is "xor al,al; ret" on C_CSPlayerPawn:
//   for a player whose real gloves are default nothing on the client hides them.
#define DEFAULTGLOVESSHOWN_PATTERN "40 53 48 83 EC 40 48 8B D9 48 85 C9 0F 84 ? ? ? ? 8B 15 ? ? ? ? E8 ? ? ? ? 83 F8 FF 0F 84 ? ? ? ? 48 8B 15"
#define GLOVEBODYGROUP_PATTERN "48 85 C9 0F 84 ? ? ? ? 48 89 5C 24 08 48 89 7C 24 10 55 48 8B EC 48 83 EC 30 0F B6 DA 48 8B F9 8B 15"
#define HASONGOINGMATCH_PATTERN "0F B6 05 ? ? ? ? 24 ? C3"
#define ACTIONRECONNECTTOONGOINGMATCH_PATTERN "48 83 EC ? F6 05 ? ? ? ? ? 74 ? 48 8B 0D"
#define ACTIONABANDONONGOINGMATCH_PATTERN "40 57 48 83 EC ? 33 FF"
#define ACTIONMATCHMAKING_PATTERN "48 89 5C 24 ? 55 57 41 56 48 81 EC ? ? ? ? 48 8B 0D"
#define GETCOOLDOWNSECONDSREMAINING_PATTERN "48 83 EC ? 8B 05 ? ? ? ? C1 E8 ? A8 ? 74 ? 48 8D 4C 24"
#define GETCOOLDOWNTYPE_PATTERN "8B 15 ? ? ? ? 8D 42 ? 83 F8"
#define COOLDOWNISPERMANENT_PATTERN "8B 0D ? ? ? ? 8D 41 ? A9"
#define GETCOOLDOWNREASON_PATTERN "8B 05 ? ? ? ? 48 8D 15 ? ? ? ? FF C8"
#define ACTIONACKNOWLEDGEPENALTY_PATTERN "E9 ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? 48 89 5C 24 ? 48 89 74 24 ? 57 48 81 EC ? ? ? ? 41 8B D9"
#define SHOWFAIRPLAYGUIDELINESFORCOOLDOWN_PATTERN "8B 05 ? ? ? ? 32 D2"
#define GETTOURNAMENTTEAMCOUNT_PATTERN "40 53 48 83 EC ? 8B 05 ? ? ? ? 33 DB C1 E8 ? A8 ? 74 ? 48 8B 05 ? ? ? ? 48 8D 0D ? ? ? ? 48 85 C0 48 0F 45 C8 8B 41 ? ? ? A8 ? 74 ? 48 8B 49 ? 48 83 E1 ? 48 83 79 ? ? 76 ? ? ? ? ? ? 74 ? FF 15 ? ? ? ? 85 C0 0F 44 1D ? ? ? ? 8B C3 48 83 C4 ? 5B C3 48 89 5C 24"
#define GETTOURNAMENTTEAMNAMEBYINDEX_PATTERN "40 53 48 83 EC ? 8B 05 ? ? ? ? C1 E8 ? 49 63 D8 A8 ? 74 ? 48 8B 05 ? ? ? ? 48 8D 0D ? ? ? ? 48 85 C0 48 0F 45 C8 8B 41 ? ? ? A8 ? 74 ? 48 8B 49 ? 48 83 E1 ? 48 83 79 ? ? 76 ? ? ? ? ? ? 00 74 ? FF 15 ? ? ? ? 85 C0 75 ? 85 DB 78 ? 3B 1D ? ? ? ? 7D ? 48 8B 05 ? ? ? ? 48 8B 54 D8 ? 8B 42 ? C1 E8 ? A8 ? 74 ? 48 8B 42 ? 48 83 E0 ? 48 83 78 ? ? 76 ? ? ? ? 48 83 C4 ? 5B C3 48 8D 05 ? ? ? ? 48 83 C4 ? 5B C3 ? ? ? ? 48 89 5C 24"
#define GETTOURNAMENTTEAMTAGBYINDEX_PATTERN "40 53 48 83 EC ? 8B 05 ? ? ? ? C1 E8 ? 49 63 D8 A8 ? 74 ? 48 8B 05 ? ? ? ? 48 8D 0D ? ? ? ? 48 85 C0 48 0F 45 C8 8B 41 ? ? ? A8 ? 74 ? 48 8B 49 ? 48 83 E1 ? 48 83 79 ? ? 76 ? ? ? ? ? ? 00 74 ? FF 15 ? ? ? ? 85 C0 75 ? 85 DB 78 ? 3B 1D ? ? ? ? 7D ? 48 8B 05 ? ? ? ? 48 8B 44 D8"
#define GETTOURNAMENTTEAMFLAGBYINDEX_PATTERN "40 53 48 83 EC ? 8B 05 ? ? ? ? C1 E8 ? 49 63 D8 A8 ? 74 ? 48 8B 05 ? ? ? ? 48 8D 0D ? ? ? ? 48 85 C0 48 0F 45 C8 8B 41 ? ? ? A8 ? 74 ? 48 8B 49 ? 48 83 E1 ? 48 83 79 ? ? 76 ? ? ? ? ? ? 00 74 ? FF 15 ? ? ? ? 85 C0 75 ? 85 DB 78 ? 3B 1D ? ? ? ? 7D ? 48 8B 05 ? ? ? ? 48 8B 54 D8 ? 8B 42 ? ? ? A8"
#define GETTOURNAMENTTEAMNAMEBYID_PATTERN "48 89 5C 24 ? 57 48 83 EC ? 8B 05 ? ? ? ? 33 DB C1 E8 ? 41 8B F8 A8 ? 0F 84 ? ? ? ? 48 8B 05 ? ? ? ? 48 8D 0D ? ? ? ? 48 85 C0 48 0F 45 C8 8B 41 ? ? ? A8 ? 74 ? 48 8B 49 ? 48 83 E1 ? 48 83 79 ? ? 76 ? ? ? ? ? ? 74 ? FF 15 ? ? ? ? 85 C0 75 ? 48 63 05 ? ? ? ? 85 C0 7E ? 4C 8B 15 ? ? ? ? 4C 8B C8 48 8B CB 49 8D 52 ? 66 0F 1F 44 00 ? ? ? ? 41 8B 40 ? C1 E8"
#define GETTOURNAMENTTEAMTAGBYID_PATTERN "48 89 5C 24 ? 57 48 83 EC ? 8B 05 ? ? ? ? 33 DB C1 E8 ? 41 8B F8 A8 ? 74"
#define GETTOURNAMENTTEAMFLAGBYID_PATTERN "48 89 5C 24 ? 57 48 83 EC ? 8B 05 ? ? ? ? 33 DB C1 E8 ? 41 8B F8 A8 ? 0F 84 ? ? ? ? 48 8B 05 ? ? ? ? 48 8D 0D ? ? ? ? 48 85 C0 48 0F 45 C8 8B 41 ? ? ? A8 ? 74 ? 48 8B 49 ? 48 83 E1 ? 48 83 79 ? ? 76 ? ? ? ? ? ? 74 ? FF 15 ? ? ? ? 85 C0 75 ? 48 63 05 ? ? ? ? 85 C0 7E ? 4C 8B 15 ? ? ? ? 4C 8B C8 48 8B CB 49 8D 52 ? 66 0F 1F 44 00 ? ? ? ? 41 8B 40 ? ? ? A8"
#define GETTOURNAMENTSTAGECOUNT_PATTERN "40 53 48 83 EC ? 8B 05 ? ? ? ? 33 DB C1 E8 ? A8 ? 74 ? 48 8B 05 ? ? ? ? 48 8D 0D ? ? ? ? 48 85 C0 48 0F 45 C8 8B 41 ? ? ? A8 ? 74 ? 48 8B 49 ? 48 83 E1 ? 48 83 79 ? ? 76 ? ? ? ? ? ? 74 ? FF 15 ? ? ? ? 85 C0 0F 44 1D ? ? ? ? 8B C3 48 83 C4 ? 5B C3 40 53"
#define GETTOURNAMENTSTAGENAMEBYINDEX_PATTERN "40 53 48 83 EC ? 8B 05 ? ? ? ? C1 E8 ? 49 63 D8 A8 ? 74 ? 48 8B 05 ? ? ? ? 48 8D 0D ? ? ? ? 48 85 C0 48 0F 45 C8 8B 41 ? ? ? A8 ? 74 ? 48 8B 49 ? 48 83 E1 ? 48 83 79 ? ? 76 ? ? ? ? ? ? 00 74 ? FF 15 ? ? ? ? 85 C0 75 ? 85 DB 78 ? 3B 1D ? ? ? ? 7D ? 48 8B 05 ? ? ? ? 48 8B 54 D8 ? 8B 42 ? C1 E8 ? A8 ? 74 ? 48 8B 42 ? 48 83 E0 ? 48 83 78 ? ? 76 ? ? ? ? 48 83 C4 ? 5B C3 48 8D 05 ? ? ? ? 48 83 C4 ? 5B C3 ? ? ? ? 40 53"
#define GETDIRECTCHALLENGECODE_PATTERN "48 83 EC ? F7 05"
#define GETDIRECTCHALLENGECODEFORCLAN_PATTERN "48 81 EC ? ? ? ? 85 D2"
#define GENERATEDIRECTCHALLENGECODE_PATTERN "48 83 EC ? E8 ? ? ? ? 48 8B 05"
#define VALIDATEDIRECTCHALLENGECODE_PATTERN "40 53 57 48 83 EC ? 49 8B F8 48 8B DA 48 85 D2"
#define GETROTATINGOFFICIALMAPGROUPCURRENTSTATE_PATTERN "48 81 EC ? ? ? ? 48 8B CA 48 8D 15"
#define GETCURRENTDISPLAYMODE_PATTERN "40 55 56 48 8D 6C 24 ? 48 81 EC ? ? ? ? 48 8B 0D"
#define GETGRAPHICSDRIVERINFO_PATTERN "48 89 5C 24 ? 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 ? ? ? ? 48 81 EC ? ? ? ? 4C 8B E2 48 8D 4D"
#define GETSETTINGINFO_PATTERN "40 55 56 57 41 54 41 55 41 56 41 57 48 81 EC ? ? ? ? 48 8D 6C 24 ? 83 7A ? 00"
#define SETSETTINGSTRING_PATTERN "48 89 74 24 ? 57 48 81 EC ? ? ? ? 48 8D 4C 24 ? 49 8B F8"
#define GETSETTINGSTRING_PATTERN "40 53 48 83 EC ? 48 8D 4C 24 ? E8 ? ? ? ? 48 8B 54 24"
#define CREATESESSION_PATTERN "40 55 48 8D AC 24 ? ? ? ? 48 81 EC ? ? ? ? 48 8B 0D ? ? ? ? ? ? ? FF 50"
#define STARTMATCHMAKING_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 56 57 41 56 48 83 EC ? 48 8B F9 49 8B D9"
#define CLOSESESSION_PATTERN "48 8B 0D ? ? ? ? ? ? ? 48 FF A0 ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? C2 00 00 ? ? ? ? ? ? ? ? ? ? ? ? ? 48 63 C2"
#define ISSESSIONACTIVE_PATTERN "48 83 EC ? 48 8B 0D ? ? ? ? ? ? ? FF 50 ? 48 85 C0 0F 95 C0 48 83 C4 ? C3 ? ? ? ? 48 89 5C 24"
#define UPDATESESSIONSETTINGS_PATTERN "48 89 5C 24 ? 57 48 83 EC ? 48 8B 0D ? ? ? ? 48 8B DA ? ? ? FF 50"
#define GETSESSIONSETTINGS_PATTERN "40 53 48 83 EC ? 48 8B 0D ? ? ? ? 48 8B DA ? ? ? FF 50 ? 48 85 C0"
#define LAUNCHTRAININGMAP_PATTERN "E9 ? ? ? ? ? ? ? ? ? ? ? ? ? ? ? 48 89 5C 24 ? 57 48 81 EC ? ? ? ? 48 8B 05"
#define LAUNCHWARMUPMAP_PATTERN "48 89 5C 24 ? 57 48 81 EC ? ? ? ? 48 8B 05 ? ? ? ? 48 8D 3D"
#define GETMAPWAITTIMEINSECONDS_PATTERN "48 83 EC ? 49 8B C0 4C 8B D2 48 85 D2 74 ? 48 85 C0 74 ? 48 8D 4C 24 ? 41 B0 ? 48 89 4C 24 ? 4C 8D 4C 24 ? 49 8B CA 48 8B D0 E8 ? ? ? ? 84 C0 74 ? 8B 54 24 ? 4C 8D 4C 24 ? 8B 4C 24 ? 4C 8D 44 24 ? E8 ? ? ? ? 8B 44 24 ? 48 83 C4 ? C3 33 C0 48 83 C4 ? C3 ? ? ? ? 83 3D ? ? ? ? 00"
#define GETPLAYERSINQUEUEFORMAP_PATTERN "48 83 EC ? 49 8B C0 4C 8B D2 48 85 D2 74 ? 48 85 C0 74 ? 48 8D 4C 24 ? 41 B0 ? 48 89 4C 24 ? 4C 8D 4C 24 ? 49 8B CA 48 8B D0 E8 ? ? ? ? 84 C0 74 ? 8B 54 24 ? 4C 8D 4C 24 ? 8B 4C 24 ? 4C 8D 44 24 ? E8 ? ? ? ? 8B 44 24 ? 48 83 C4 ? C3 33 C0 48 83 C4 ? C3 ? ? ? ? 48 89 5C 24"
#define ISPARTYMEMBER_PATTERN "48 89 5C 24 ? 57 48 83 EC ? 48 85 D2 74"
#define KICKPLAYER_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B D9 48 8B F2 48 8B 0D"
#define STOPMATCHMAKING_PATTERN "48 8B 41 ? 48 8D 15 ? ? ? ? 48 83 C1"
#define GETTIMESPENTMATCHMAKING_PATTERN "40 53 48 83 EC ? 48 8B D9 FF 15 ? ? ? ? 2B 43"
#define GETMATCHMAKINGSTATUSSTRING_PATTERN "40 53 48 83 EC ? 8B 15 ? ? ? ? 48 8B D9 65 48 8B 04 25 ? ? ? ? B9 ? ? ? ? ? ? ? ? ? ? ? 39 05 ? ? ? ? 7F ? 48 8D 0D"
#define GETHOSTSTEAMID_PATTERN "40 53 48 83 EC ? 48 8B 0D ? ? ? ? ? ? ? FF 50 ? 48 8B 0D"
#define GETCONFIRMEDMATCHPLAYERCOUNT_PATTERN "48 8B 05 ? ? ? ? 48 8D 0D ? ? ? ? 48 85 C0 48 0F 45 C8 48 83 C1"
#define GETREACHABLEDATACENTERS_PATTERN "48 89 54 24 ? 53 55 56 57 41 54 41 57"
#define CHANGETEAMMATECOLOR_PATTERN "48 83 EC ? 8B 0D ? ? ? ? 65 48 8B 04 25 ? ? ? ? BA ? ? ? ? ? ? ? ? ? ? ? 39 05 ? ? ? ? 7F ? 48 8B 05 ? ? ? ? 48 8D 0D"
#define ISFAKEPLAYER_PATTERN "48 89 5C 24 ? 55 48 83 EC ? 48 8B DA 48 8B E9 E8 ? ? ? ? 48 8B C8 E8 ? ? ? ? 83 F8 ? 0F 84 ? ? ? ? 48 83 3D ? ? ? ? 00 0F 84 ? ? ? ? 48 89 74 24 ? 48 8B CB 48 89 7C 24 ? FF 15 ? ? ? ? 48 8B 3D ? ? ? ? 33 DB"
#define GETPLAYERSTATUS_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 41 54 41 55 41 56 41 57 48 83 EC ? 4C 8B E2"
#define GETPLAYERPREMIERRANKSTATSOBJECT_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC ? ? ? ? 48 8B DA 48 8B 7F"
#define ISPLAYERCONNECTED_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA FF 15 ? ? ? ? 48 8B 1D ? ? ? ? 33 C9 48 8B F0 33 FF 8B 5B ? 0F 1F 80 ? ? ? ? 3B CB 74 ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88 ? ? ? ? C1 E9 ? F6 C1 ? 74 ? 48 63 C7 EB ? 48 8B C8 E8 ? ? ? ? 48 3B C6 74 ? 8D 4F ? 8B F9 EB ? BF ? ? ? ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88"
#define ISPLAYERALIVE_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA FF 15 ? ? ? ? 48 8B 1D ? ? ? ? 33 C9 48 8B F0 33 FF 8B 5B ? 0F 1F 80 ? ? ? ? 3B CB 74 ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88 ? ? ? ? C1 E9 ? F6 C1 ? 74 ? 48 63 C7 EB ? 48 8B C8 E8 ? ? ? ? 48 3B C6 74 ? 8D 4F ? 8B F9 EB ? BF ? ? ? ? 8B CF E8 ? ? ? ? 48 8B C8"
#define GETPLAYERPING_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA FF 15 ? ? ? ? 48 8B 1D ? ? ? ? 33 C9 48 8B F0 33 FF 8B 5B ? 0F 1F 80 ? ? ? ? 3B CB 74 ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88 ? ? ? ? C1 E9 ? F6 C1 ? 74 ? 48 63 C7 EB ? 48 8B C8 E8 ? ? ? ? 48 3B C6 74 ? 8D 4F ? 8B F9 EB ? BF ? ? ? ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 48 8B C8 48 8B 5C 24 ? 48 8B 74 24 ? 48 83 C4 ? 5F E9 ? ? ? ? 48 8B 5C 24 ? B8 ? ? ? ? 48 8B 74 24 ? 48 83 C4 ? 5F C3 ? ? ? ? ? ? ? ? ? ? ? ? 48 89 5C 24 ? 48 89 6C 24"
#define GETPLAYERKILLS_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA FF 15 ? ? ? ? 48 8B 1D ? ? ? ? 33 C9 48 8B F0 33 FF 8B 5B ? 0F 1F 80 ? ? ? ? 3B CB 74 ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88 ? ? ? ? C1 E9 ? F6 C1 ? 74 ? 48 63 C7 EB ? 48 8B C8 E8 ? ? ? ? 48 3B C6 74 ? 8D 4F ? 8B F9 EB ? BF ? ? ? ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 48 8B 88 ? ? ? ? 48 8B 5C 24 ? 48 8B 74 24 ? 48 83 C4 ? 5F E9 ? ? ? ? 48 8B 5C 24 ? B8 ? ? ? ? 48 8B 74 24 ? 48 83 C4 ? 5F C3 ? ? ? ? ? ? ? ? 40 53"
#define GETPLAYERROUNDKILLS_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA FF 15 ? ? ? ? 48 8B 1D ? ? ? ? 33 C9 48 8B F0 33 FF 8B 5B ? 0F 1F 80 ? ? ? ? 3B CB 74 ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88 ? ? ? ? C1 E9 ? F6 C1 ? 74 ? 48 63 C7 EB ? 48 8B C8 E8 ? ? ? ? 48 3B C6 74 ? 8D 4F ? 8B F9 EB ? BF ? ? ? ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 48 8B 88 ? ? ? ? 48 8B 5C 24 ? 48 8B 74 24 ? 48 83 C4 ? 5F E9 ? ? ? ? 48 8B 5C 24 ? B8 ? ? ? ? 48 8B 74 24 ? 48 83 C4 ? 5F C3 ? ? ? ? ? ? ? ? 48 89 5C 24 ? 48 89 74 24"
#define GETPLAYERASSISTS_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA FF 15 ? ? ? ? 48 8B 1D ? ? ? ? 33 C9 48 8B F0 33 FF 8B 5B ? 0F 1F 80 ? ? ? ? 3B CB 74 ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88 ? ? ? ? C1 E9 ? F6 C1 ? 74 ? 48 63 C7 EB ? 48 8B C8 E8 ? ? ? ? 48 3B C6 74 ? 8D 4F ? 8B F9 EB ? BF ? ? ? ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 48 8B 88 ? ? ? ? 48 8B 5C 24 ? 48 8B 74 24 ? 48 83 C4 ? 5F E9 ? ? ? ? 48 8B 5C 24 ? B8 ? ? ? ? 48 8B 74 24 ? 48 83 C4 ? 5F C3 ? ? ? ? ? ? ? ? 48 89 5C 24 ? 48 89 6C 24"
#define GETPLAYERDEATHS_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA FF 15 ? ? ? ? 48 8B 1D ? ? ? ? 33 C9 48 8B F0 33 FF 8B 5B ? 0F 1F 80 ? ? ? ? 3B CB 74 ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88 ? ? ? ? C1 E9 ? F6 C1 ? 74 ? 48 63 C7 EB ? 48 8B C8 E8 ? ? ? ? 48 3B C6 74 ? 8D 4F ? 8B F9 EB ? BF ? ? ? ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 48 8B 88 ? ? ? ? 48 8B 5C 24 ? 48 8B 74 24 ? 48 83 C4 ? 5F E9 ? ? ? ? 48 8B 5C 24 ? B8 ? ? ? ? 48 8B 74 24 ? 48 83 C4 ? 5F C3 ? ? ? ? ? ? ? ? 48 83 EC"
#define GETPLAYERMVPS_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA FF 15 ? ? ? ? 48 8B 1D ? ? ? ? 33 C9 48 8B F0 33 FF 8B 5B ? 0F 1F 80 ? ? ? ? 3B CB 74 ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88 ? ? ? ? C1 E9 ? F6 C1 ? 74 ? 48 63 C7 EB ? 48 8B C8 E8 ? ? ? ? 48 3B C6 74 ? 8D 4F ? 8B F9 EB ? BF ? ? ? ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 48 8B C8 48 8B 5C 24 ? 48 8B 74 24 ? 48 83 C4 ? 5F E9 ? ? ? ? 48 8B 5C 24 ? B8 ? ? ? ? 48 8B 74 24 ? 48 83 C4 ? 5F C3 ? ? ? ? ? ? ? ? ? ? ? ? 48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8B CA FF 15 ? ? ? ? 48 8B 1D ? ? ? ? 33 C9 48 8B F0 33 FF 8B 5B ? 0F 1F 80 ? ? ? ? 3B CB 74 ? 8B CF E8 ? ? ? ? 48 85 C0 74 ? 8B 88 ? ? ? ? C1 E9 ? F6 C1 ? 74 ? 48 63 C7 EB ? 48 8B C8 E8 ? ? ? ? 48 3B C6 74 ? 8D 4F ? 8B F9 EB ? BF ? ? ? ? 8B CF E8"
#define GETPLAYERMONEY_PATTERN "48 89 5C 24 ? 55 48 83 EC ? 48 8B DA 48 8B E9 E8 ? ? ? ? 48 8B C8 E8 ? ? ? ? 83 F8 ? 0F 84 ? ? ? ? 48 83 3D ? ? ? ? 00 0F 84 ? ? ? ? 48 89 74 24 ? 48 8B CB 48 89 7C 24 ? FF 15 ? ? ? ? 48 8B 3D ? ? ? ? 33 C9"
#define GETPLAYERVOICEVOLUME_PATTERN "40 53 48 83 EC ? 48 8B 05 ? ? ? ? ? ? ? 48 8B 99"
#define SETPLAYERVOICEVOLUME_PATTERN "40 53 48 83 EC ? 48 8B 05 ? ? ? ? 0F 29 74 24"
#define GETMAPSINCURRENTMAPGROUP_PATTERN "33 D2 E9 ? ? ? ? ? ? ? ? ? ? ? ? ? 40 53 55"

// materialsystem2.dll
#define CREATEMATERIAL_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 41 56 48 81 EC ? ? ? ? 48 8B 05 ? ? ? ? 48 8B F2"

// soundsystem.dll
#define PLAYVSND_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 48 89 7C 24 ? 55 48 8D 6C 24 ? 48 81 EC ? ? ? ? 33 F6 C7 45 ? ? ? ? ? 4C 8B C1"
#define SETSOUNDMIXER_PATTERN "48 85 C9 0F 84 ? ? ? ? 56 57"

// scenesystem.dll
#define CANIMATABLESCENEOBJECTDESCRENDER_PATTERN "48 8B C4 48 89 50 ? 48 89 48 ? 53 56"
#define DRAWLIGHTSCENE_PATTERN "? ? ? ? F2 0F 10 42 ? F2 0F 11 41 ? 8B 42 ? 89 41 ? F2 0F 10 42 ? F2 0F 11 41 ? 8B 42 ? 89 41 ? 8B 42 ? 89 41 ? 8B 42"
#define DRAWAGGREGATESCENEOBJECTARRAY_PATTERN "48 8B C4 48 89 50 ? 48 89 48 ? 55 53 56 57 41 54 41 55 41 56 41 57 48 8D A8 ? ? ? ? 48 81 EC ? ? ? ? 0F 29 70"
#define DRAWAGGREGATESCENEOBJECT_PATTERN "48 8B C4 4C 89 40 ? 48 89 50 ? 55 53 41 57"
#define SKYBOXDRAWARRAY_PATTERN "45 85 C9 0F 8E ? ? ? ? 4C 8B DC"
#define GENERATEPRIMITIVES_PATTERN "48 8B C4 48 89 58 ? 4C 89 40 ? 48 89 50"
#define UPDATELIGHTOBJECT_PATTERN "48 89 54 24 ? 55 57 41 56 48 83 EC"
#define TONEMAPUPDATE_PATTERN "48 89 5C 24 ? 57 48 83 EC ? BF ? ? ? ? 48 8D 05"

// engine2.dll
#define GETASPECTRATIO_PATTERN "48 83 EC ? 48 8D 0D ? ? ? ? E8 ? ? ? ? 0F 57 C9"
#define ISINGAME_PATTERN "48 8B 05 ? ? ? ? 48 85 C0 74 ? 80 B8 ? ? ? ? 00 75 ? 83 B8 ? ? ? ? ? 7C"
#define ISCONNECTED_PATTERN "48 8B 05 ? ? ? ? 48 85 C0 74 ? 83 B8 ? ? ? ? ? 0F 9D C0"
#define RUNCOMMAND_PATTERN "48 8B C4 48 89 58 ? 48 89 68 ? 48 89 70 ? 57 41 56 41 57 48 81 EC ? ? ? ? 0F 29 70 ? 41 0F B6 E9"
#define GETLEVELNAME_PATTERN "48 83 EC ? E8 ? ? ? ? 84 C0 74 ? 48 8D 05 ? ? ? ? 48 83 C4 ? C3 48 8B 0D ? ? ? ? 48 85 C9 74 ? 83 B9 ? ? ? ? ? 7C ? 48 8B 89 ? ? ? ? 48 8D 05 ? ? ? ? 48 85 C9 48 0F 45 C1 48 83 C4 ? C3 48 8D 05 ? ? ? ? 48 83 C4 ? C3 ? ? ? ? ? ? ? ? ? ? ? ? 48 83 EC"
#define GETLEVELNAMESHORT_PATTERN "48 83 EC ? E8 ? ? ? ? 84 C0 74 ? 48 8D 05 ? ? ? ? 48 83 C4 ? C3 48 8B 0D ? ? ? ? 48 85 C9 74 ? 83 B9 ? ? ? ? ? 7C ? 48 8B 89 ? ? ? ? 48 8D 05 ? ? ? ? 48 85 C9 48 0F 45 C1 48 83 C4 ? C3 48 8D 05 ? ? ? ? 48 83 C4 ? C3 ? ? ? ? ? ? ? ? ? ? ? ? 48 8B 0D"
#define CONNECT_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 83 EC ? 44 89 81"

// tier0.dll
#define LOADKV3_PROC_ADDRESS "?LoadKV3@@YA_NPEAVKeyValues3@@PEAVCUtlString@@PEBDAEBUKV3ID_t@@2I@Z"
