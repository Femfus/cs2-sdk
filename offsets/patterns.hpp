#pragma once

// IDA-style signatures. Only the ones some branch of the SDK uses are kept.

// client.dll
#define CREATEMOVE_PATTERN "48 8B C4 4C 89 40 ? 48 89 48 ? 55 53 57"
#define OVERRIDEVIEW_PATTERN "40 53 57 48 83 EC ? 48 8B FA E8"
#define REGENERATEWEAPONSKINS_PATTERN "48 83 EC ? E8 ? ? ? ? 48 85 C0 0F 84 ? ? ? ? 48 8B 10"
#define TRACESHAPE_PATTERN "48 89 54 24 ? 48 89 4C 24 ? 55 53 56 57 41 54 41 56 41 57 48 8D AC 24 ? ? ? ? B8"
#define CHANGEMODEL_PATTERN "40 53 48 83 EC ? 48 8B D9 4C 8B C2 48 8B 0D ? ? ? ? 48 8D 54 24"
#define FRAMESTAGENOTIFY_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 57 48 83 EC ? 48 8B F9 33 ED 48 8B 89"
#define EQUIPITEMINLOADOUT_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 89 54 24 ? 57 41 54 41 55 41 56 41 57 48 83 EC ? 0F B7 FA"
#define SETMESHGROUPMASK_PATTERN "40 53 48 83 EC ? ? ? ? 48 8B D9 4C 39 81"
#define GAMETRACEMANAGER_PATTERN "48 8B 0D ? ? ? ? ? ? ? ? 48 03 F6" // 0x3, 0x7
#define INITTRACEDATA_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 48 8D 79 ? 33 F6 C7 47"
#define INITTRACEINFO_PATTERN "40 55 41 55 41 57 48 83 EC"
#define INITFILTER_PATTERN "48 89 5C 24 ? 48 89 74 24 ? 57 48 83 EC ? 0F B6 41 ? 33 FF 24"
#define CREATETRACE_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 41 56 41 57 48 83 EC ? ? ? ? ? 4D 8D 71"
#define GETTRACEINFO_PATTERN "48 89 5C 24 ? 48 89 6C 24 ? 48 89 74 24 ? 57 48 81 EC ? ? ? ? 48 8B E9 0F 29 74 24"
#define HANDLEBULLETPENETRATION_PATTERN "48 8B C4 44 89 48 ? 48 89 50 ? 48 89 48 ? 55 57"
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

// engine2.dll
#define RUNCOMMAND_PATTERN "48 8B C4 48 89 58 ? 48 89 68 ? 48 89 70 ? 57 41 56 41 57 48 81 EC ? ? ? ? 0F 29 70 ? 41 0F B6 E9"
