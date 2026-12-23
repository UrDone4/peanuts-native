# Super Mario 64 (`010049900F546001`)
<!-- games table row: sdk=10.8.1 | engine=NERD's N64 layer (EmuAppNX64) | graphics=Vulkan -->

Super Mario 64 in Super Mario 3D All-Stars: program 1 of the application `010049900F546000`, update 1.1.4 (v393216), SDK 10.8.1. NERD's N64 layer (EmuAppNX64), rendering with **Vulkan**. The N64 code ships translated ahead of time into an NRO (`nro/05_UNSMJ3.002.nro`, which defines the `N64_Cpp_Block_*` tables `main` imports), and the game's JIT plugin translates the rest as it runs. Plays on Android with guest Vulkan (AYN Odin 3; see [Status](#status)).

## What it needs

| Setting | Where | Why |
|---|---|---|
| `guest_vulkan e96321640d68646035496a0a1f082422` | [`game.tsv`](game.tsv) | on Android the game's Vulkan goes to the phone's driver (`vka_guest.c`), as Sunshine's and Galaxy's |
| `guest_min_images 2` | `game.tsv` | the game asks for one image more than the surface's minimum and keeps only 3 framebuffers. See [Status](#status) |
| `modules main sdk` | `game.tsv` | `subsdk0` (NintendoSDK_Vulkan, NVIDIA's driver), `subsdk1` (NintendoSDK_OpenGL) and `subsdk2` (GLSLC) are not loaded |
| Engine: `nn::jit` served by the host; guest descriptor pools that may free their sets; `web::OfflineWebSession` stood in for | `hle_jit.c`, `vka_guest.c`, `hle_offline.c` | see [Status](#status) |

## Builds

| Module | Build ID |
|---|---|
| `main` | `e96321640d68646035496a0a1f082422` |
| `sdk` | `a847ad19684f06ea3628f1a0671c07c8` |

## Status

Plays on Android with guest Vulkan, at 30 fps, the game's own rate. Not run on the iPhone or the Mac (the host's JIT service needs Linux's memfd). Four things were needed:

- **`nn::jit`:** at boot the game sets up a JIT environment (`main+0x28c0`) with the plugin `nro/EmuSystemJITPlugin.nro`, `.nrr/EmuAppNX64.nrr` and 0x18400000 bytes of its own memory, then asks `GenerateCode` for commands 1 to 4. Command 3 makes 14 MB of code at boot and command 4 more as play reaches new N64 code. Without a service its tables stayed empty and it faulted at `main+0x70f0c` 0.4 s in. The host is the service ([The JIT service](../../peanuts-docs/reference/services.md#the-jit-service-nnjit)).
- **Three swapchain images:** the game asks for the surface's minimum plus one and keeps 3 framebuffers (+0x48 to +0x58 of its swapchain state; its teardown at `main+0x9b00`). The host's default minimum of 3 made it ask for 4: the fourth framebuffer was written over its descriptor pool's handle, and the fourth frame's render pass crashed Turnip (a null attachment). On the Switch the minimum is 2, as `guest_min_images 2` tells it.
- **Descriptor sets freed and reused:** the game frees a texture's set from a pool made without `VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT`. Turnip never reused the space, and after 47 s of play an allocation failed and the driver read a null set ([Descriptor sets freed from a pool that does not allow it](../../peanuts-docs/reference/rendering.md#descriptor-sets-freed-from-a-pool-that-does-not-allow-it-guest-vulkan)).
- **The collection's menu page session:** as Sunshine's ([A persistent offline page session](../../peanuts-docs/reference/services.md#a-persistent-offline-page-session-webofflinewebsession)).

## Tested on

A test app with the engine change (`-PnxGames=…,010049900F546001`, generic host), the pack built on the device from an unsigned build kit; update 1.1.4 over the base game, an existing save. Frame rates from the log's `fps` and `guest frame times` lines.

| Device | Driver | Result |
|---|---|---|
| AYN Odin 3 (Snapdragon 8 Elite, Adreno 830, 14.8 GiB, Android 15) | Turnip Gen8 patched V41 (Mesa 27.0.0-devel da3f9ea9b1, Vulkan 1.4.370) | played for a long session with no crash; 29.9 fps, frame times p50 33.4 ms, p95 33.8 ms (the 47 s run before the descriptor pool change) |

## Open

- Qualcomm's driver: not run.
- The collection's menu: the HTML page over the game (StardustMenu) has no page here, since the host's session stands in for it.
