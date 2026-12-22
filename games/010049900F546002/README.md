# Super Mario Sunshine (`010049900F546002`)
<!-- games table row: sdk=9.5.1 | engine=NERD's Hagi GameCube layer | graphics=Vulkan -->

Super Mario Sunshine in Super Mario 3D All-Stars: program 2 of the application `010049900F546000`, update 1.1.4 (v393216), SDK 9.5.1. NERD's Hagi layer, as in [Super Mario Galaxy](../010099C022B96000/README.md), here for the GameCube: the game's code is an NRO in an `.nrolz` container (`nro0`, loaded at boot), the disc is `MarioSunshine/Super_Mario_Sunshine_Stardust-trimmed.gcm`, and the layer renders with **Vulkan**, building its SPIR-V at run time. Plays on Android with guest Vulkan (AYN Odin 3; see [Status](#status)).

## What it needs

| Setting | Where | Why |
|---|---|---|
| `guest_vulkan b21e3733e11d6fcf1a8d57ce51bef4a5` | [`game.tsv`](game.tsv) | on Android the game's Vulkan goes to the phone's driver (`vka_guest.c`), as Galaxy's and Hades' |
| `guest_min_images 2` | `game.tsv` | the number of swapchain images it asks for, as Galaxy (the same Hagi layer, which traps when the surface's minimum is above it) |
| 4 GB block: `mem_reserve 0x100000000`, `mem_alias 0x10000000`, `mem_stack 0x10000000` | `game.tsv` | `main` sets a 3.08 GB heap at boot (`SetHeapSize 0xc5400000`). See [Memory](#memory) |
| `op_mode handheld` | `game.tsv` | the Hagi preset: handheld controls |
| `modules main subsdk0 sdk` | `game.tsv` | `subsdk1` (NintendoSDK_OpenGL) and `subsdk2` (NintendoSDK_Vulkan, NVIDIA's driver) are not loaded |
| Engine: invalid SPIR-V rewritten, guest instance layers dropped, `web::OfflineWebSession` stood in for | `vka_guest.c`, `vka_spv_guestfix.h`, `hle_offline.c` | see [Status](#status) |

## Builds

| Module | Build ID |
|---|---|
| `main` | `b21e3733e11d6fcf1a8d57ce51bef4a5` |
| `subsdk0` (NintendoSDK_movie) | `3b1090649ca17ee83e29f43600b63be5` |
| `sdk` | `cdb385c299fdba2786299ea08a86ca25` |

## Memory

- `main` sets a 3.08 GB heap (`SetHeapSize 0xc5400000`) at boot. The provisional profile's 5 GB block with a 4.4 GB alias region left a 0.12 GB heap region, and the heap failed.
- The block is 4 GB with 256 MB alias and stack regions, as Hades', so the heap region is 3.25 GB (`[mem] heap 3.08 GB (heap region 3.25 GB)`). The NPDM declares a 39-bit address space, so the alias region is the Switch's 64 GB anyway, reserved without commit, and 8 MB of system resource.

## Status

Plays on Android with guest Vulkan: the opening to Delfino Plaza at 30 fps, the game's own rate, with the scene drawn right on Turnip and on Qualcomm's driver. Its own pause menu (+) works: saving, and back to its title screen. Not run on the iPhone or the Mac. Four things were needed:

- **Instance layers:** the game asks for the Switch's `VK_LAYER_NN_vi_swapchain`, and `vkCreateInstance` failed with `VK_ERROR_LAYER_NOT_PRESENT`. The guest's layers are not enabled (`guest vkCreateInstance: layer VK_LAYER_NN_vi_swapchain not enabled`).
- **The collection's menu page session:** the collection's menu over the game is an HTML page (StardustMenu), apart from Sunshine's own pause menu, opened through a `web::OfflineWebSession` the game starts at boot; the SDK's `Start` crashed with no applet service (`sdk+0x140784`). The host stands in for the session ([A persistent offline page session](../../peanuts-docs/reference/services.md#a-persistent-offline-page-session-webofflinewebsession)).
- **Memory:** the 4 GB block in [Memory](#memory).
- **Shader decorations:** Hagi's generated SPIR-V puts `ArrayStride` on a push constant member (the texture coordinate scales of the indirect effects) and declares a `gl_FragDepth` it never writes. Turnip drew a magnified piece of the scene as a wall just ahead of Mario; Qualcomm's driver drew the sea over everything and showed what lies under the ground. The guest rewrites both as each module is made ([Invalid shader decorations from a game's own shader generator](../../peanuts-docs/reference/rendering.md#invalid-shader-decorations-from-a-games-own-shader-generator-guest-vulkan)).

## Tested on

A test app with the engine change (`-PnxGames=…,010049900F546002`, generic host), the pack built on the device from an unsigned build kit; update 1.1.4 over the base game, an existing save. The scene was checked by eye, frame rates from the log's `fps` and `guest frame times` lines.

| Device | Driver | Result |
|---|---|---|
| AYN Odin 3 (Snapdragon 8 Elite, Adreno 830, 14.8 GiB, Android 15) | Turnip Gen8 patched V41 (Mesa 27.0.0-devel da3f9ea9b1, Vulkan 1.4.370) | the opening to Delfino Plaza: 29.9 fps, frame times p50 33.4 ms, p95 40.1 ms; the scene right (before the shader fix, a wall ahead of Mario showing a magnified piece of the scene) |
| AYN Odin 3 | Qualcomm (Driver Build 3967b80d3b, 02/12/26; driver version 0x80320048; Vulkan 1.3.284) | the same: 29.9 fps, p50 33.4 ms, p95 40.1 ms; the scene right (before the shader fix, the sea over everything and what lies under the ground visible) |

## Open

- The collection's menu: the HTML page over the game (StardustMenu) has no page here, since the host's session stands in for it. Its camera settings and its return to the collection's launcher are not there. Sunshine's own pause menu is not affected.
- The other programs: program 1 (Super Mario 64, an N64 emulator on Vulkan) has no profile; program 3 (Super Mario Galaxy) is 32-bit ARM and cannot run here.
