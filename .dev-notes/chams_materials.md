# CS2 chams materials: what the shaders take (research, build 2000951)

Sources: the game's own shader list (`game/csgo/shaders_pc_dir.vpk`, 444 files), the
reconstructed shader listings in SteamTracking/GameTracking-CS2
(`game/csgo/shaders_vulkan_dir/shaders/vfx/*.slang`, made with Source 2 Viewer), the
`pak01_dir.vpk` file list (texture paths only; nothing extracted), and the strings of a few
game `.vmat_c` files. unknowncheats MCP could not start its browser; web search found no CS2
chams KV3 write-ups beyond what we already had.

Runtime materials are KV3 text -> LoadKV3 -> CMaterialSystem2::CreateMaterial. Unknown keys
are ignored silently, so "it created" does not prove a parameter did anything. Parameters
the material compiler normally derives (`Expression(...)`, e.g. g_vTexCoordXform0/1 from
g_vTexCoordScale) are not derived for KV3-made materials: set the derived value yourself.
Time-based animation happens on the GPU from the per-view time constant, so a material whose
scroll speed is in its KV3 animates by itself; changing the speed means making a new material.

## Shaders usable on player models (CsgoForward mode, skinned via D_CS_VERTEX_ANIMATION)

| Shader | Key params | Animated? |
|---|---|---|
| csgo_unlitgeneric | F_BLEND_MODE 0..6 (1 translucent, 4 additive, 5 multiply), F_TRANSLUCENT, F_VERTEX_COLOR, F_GRADIENTMODULATION (3 colour stops), g_vColorTint, g_tColor, g_vTexCoordScrollSpeed, g_flTexCoordRotation, g_vTexCoordScale/Offset/Xform0/1, F_TEXTURE_ANIMATION (sprite-sheet cells) | yes: g_vTexCoordScrollSpeed (uv/s), texture animation cells |
| csgo_complex | lit PBR. F_SELF_ILLUM + g_tSelfIllumMask + g_vSelfIllumScrollSpeed, g_flSelfIllumScale/Brightness, g_vSelfIllumTint; g_flMetalness, TextureRoughness, F_ADDITIVE_BLEND, F_TRANSLUCENT, F_PAINT_VERTEX_COLORS, F_DETAIL_TEXTURE (+g_vDetailTexCoordScale), g_vTexCoordScrollSpeed | yes: self-illum mask scroll, colour scroll |
| csgo_effects | the "effect overlay" shader: F_ADDITIVE_BLEND, colour = g_tColor(scrolled) * vertex colour * g_flColorBoost; opacity = alpha * g_flOpacityScale * g_tMask1..3 (each with g_vMaskNScale + g_vMaskNPanSpeed) * Fresnel lerp(g_flFresnelMin, g_flFresnelMax, saturate(pow(N.V, g_flFresnelExponent) * g_flFresnelFalloff)); F_DEPTH_FEATHER, distance fade | yes: g_vTexCoordScrollSpeed + three panning masks; fresnel gives a rim (min 1, max 0) |
| csgo_glass | refractive glass, F_PAINT_VERTEX_COLORS, g_flReflectance, g_flTranslucencyRemap, F_OPAQUE_CUBEMAP_REFRACTION | no |
| solidcolor | g_vColorTint, F_IGNOREZ, F_BLEND_MODE 0/1 | no |
| csgo_tools_wireframe / tools_wireframe | ToolsWireframe mode only (Hammer); no game pass | not usable: no wireframe in game |
| csgo_refract, csgo_water*, csgo_simple_liquid | need scene colour / depth inputs set up by the map renderer | not tried |

No F_WIREFRAME feature exists in any CS2 game shader.

## Textures in the game for animated looks (pak01, referenced as resource:"<path>.vtex")

- materials/effects/noise_fractal_001_mask_psd_88aff3b4.vtex (used by effects/clouds_001 with a panned mask)
- materials/dev/noise/worley_perlin_z0000_tga_37c9ebc1.vtex (cellular noise)
- materials/de_nuke/hr_nuke/caustics/caustics_004_color_mks_25af7814.vtex (caustic lines)
- items/assets/paintkits/set_graphic_design/cu_glitter_deagle_sfx_mask_psd_c2e679f0.vtex (sparkle mask: "stars")
- materials/default/default_mask_tga_fde710a5.vtex (white; fills unused slots)

## What we use (features/Chams.hpp)

- Pulse / Rainbow: per-frame vertex colour from Present (the draw entry's colour at +0x50); no new material.
- Galaxy: flat base in the secondary colour + csgo_effects additive nebula (fractal noise scrolled, worley mask panned the other way) + sparkle layer; scroll speed / scale baked -> new material when changed (debounced, capped).
- Energy: shaded base in the secondary colour + csgo_effects additive caustics scrolled.
- Rim: shaded base + csgo_effects additive fresnel rim (width = exponent, baked); rim brightness can pulse per frame.
- Glass: csgo_glass tinted + the fresnel rim.
