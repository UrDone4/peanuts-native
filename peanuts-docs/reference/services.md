# Services and SDK calls

SDK calls and system services the host answers (`engine/host/hle_*.c`). Each entry: symptom, cause, fix, the games it was found on. The [symptom index](../agents/symptoms.md) lists every symptom.

## Service connections

### SDK calls that open a system service through sm

- **Symptom:** `sm::Initialize` aborts right after `ConnectToNamedPort` (SVC 0x1F) and `SendSyncRequest` (0x21); abort inside `nn::sm::Initialize`, the log showing `SVC 0x1f` (ConnectToNamedPort, port name `sm:`) and `SVC 0x21` answered by placeholders, then an `nn::diag` abort; abort with no message at start-up in a service call the host has no hook for (`Break` from `sdk+…` with an `nn::diag` backtrace).
- **Cause:** an SDK path reached a system service the host doesn't replace: the SDK's IPC to the service fails and it calls `AbortImpl`. Often it is an SDK call the host does not hook, for example a newer overload of a hooked call.
- **Fix:** hook the public SDK entry point named in the backtrace (`HLE_FORCE` in the relevant `hle_*.c`). Symbolize the abort backtrace against the SDK's exports to find the caller (resolve the frames with `sdis.py --sym` on the decompressed module) and hook that name. List the game's imports of that service the host does not hook ([Listing a game's unhooked imports before they are met](#listing-a-games-unhooked-imports-before-they-are-met)) and add the ones that talk to a service; library helpers that only fill the game's own buffers need nothing. Look at how the game uses the result before choosing it (a `bcat` mount failure is the game's own "nothing delivered" path).
- **Found on:** [Super Mario Galaxy](../../games/010099C022B96000/README.md) (SDK 18): `nn::hid::InitializeTouchScreen(int, int)`, the SDK 18 overload of the hooked `InitializeTouchScreen()`; [Super Mario Odyssey](../../games/0100000000010000/README.md) (SDK 7): `account::OpenPreselectedUser`, then `bcat::Initialize`, then `audio::AcquireAudioDeviceSwitchNotification`, and a null read in `account::GetLastOpenedUser`.
- **Note:** the same abort from other services: `ec::InitializeForShopServiceAccessors` ([Shop service accessors](#shop-service-accessors)), `pctl::IsFreeCommunicationAvailable` ([Parental controls and free communication](#parental-controls-and-free-communication)), `oe::FinishStartupLogo` ([The startup logo](#the-startup-logo)), `hid::VibrationNode::Update` ([Vibration values flushed by the SDK's vibration graph](#vibration-values-flushed-by-the-sdks-vibration-graph)), `audio::GetAudioDeviceOutputVolume` ([Audio device output volume and names](audio.md#audio-device-output-volume-and-names)), `capsrv::InitializeForApplication` ([Album calls fail with no album](#album-calls-fail-with-no-album)), `settings::LanguageCode` ([Language codes](#language-codes)), and the rest of this file.

### SDK 3.6.0 answered as SDK 4

- SDK 3.6.0 booted to its frame loop with the provisional profile as generated and no host change: the services, the NVN API version (53, as for every SDK up to 10), the audio output and the heap all answered as for SDK 4.
- **Found on:** [Bayonetta 2](../../games/01007960049A0000/README.md) (PlatinumGames' engine in its Wii U form): what it needed was graphics ([Clears of attachments larger than the render pass](rendering.md#clears-of-attachments-larger-than-the-render-pass), [`Downsample` of a single-sample texture](rendering.md#downsample-of-a-single-sample-texture)) and a reader for its CRI CPK archives ([BNSH files in PlatinumGames DAT archives inside CRI CPK archives](shaders.md#bnsh-files-in-platinumgames-dat-archives-inside-cri-cpk-archives)); [Bayonetta](../../games/010076F0049A2000/README.md), on the same `sdk` and `subsdk0` builds, then needed no change at all (its profile is Bayonetta 2's with its own build row and tables, and the route from the boot to the first fight logged no red line). [OCTOPATH TRAVELER](../../games/010057D006492000/README.md)'s SDK 3.5.1 answered as SDK 4 as well (NVN 53.313); its audio renderer needed the update lock found without `SdkMutexType` ([No `SdkMutexType` in SDK 3](audio.md#no-sdkmutextype-in-sdk-3)).

### Listing a game's unhooked imports before they are met

Most service calls can be found before they crash, before the first boot or the next one: the calls that would abort in `sm::Initialize` (or read a null service object) are in the import list.

- **Procedure:** list `main`'s `nn::` imports (its undefined imports) that no host hook names, by namespace: the survey's import table (`nso_syms.py`), then `main`'s undefined `nn::` symbols that no hook (`HLE` / `HLE_FORCE`) names ([02](../agents/02-survey.md#imports-vs-host-hooks)), and read each one's SDK code. This gives the calls a game will make before they are met. The import list itself says where to look: diff the undefined symbols against the closest title the host already runs (and every other game's imports), drop what the host hooks, and the rest are the candidates. To find which `sdk` function aborted, map the backtrace offsets to the nearest exported symbol ([The Legend of Zelda: Tears of the Kingdom](../../games/0100F2C0115B6000/README.md) 1.4.3).
- **What needs nothing:** most `nn::os` / `nn::mem` imports run natively in `sdk`. Calls that are pure computations need nothing, nor do socket calls behind a `Socket()` that already fails offline, nor library helpers that only fill the game's own structures.
- **Hook names:** hooks are `HLE_FORCE`, `SSF`, `SKF`, `IKB_IGNORE` across `engine/host` and `engine/gfx`. `strings` misses names the symbol table stores as the tail of a longer one, so list them with `nso_syms.dynsyms`.
- **The survey table's blind spots:** it counts only names given to `HLE` / `HLE_FORCE` directly: hooks made through macros (`SKF` and `SSF` in `hle_net.c`, `TOUCH(N)` in `hle_hid.c`) show as missing. The touch-screen states (`GetTouchScreenState<16>`) were already hooked by such a macro, which the import table does not see. It once listed every vi call as unhooked: `nso_syms.py host_hooks` read only `engine/host`, and the vi hooks are in `engine/gfx` (it reads `engine/gfx` and `engine/gfx/nvn` now; found on [Absolum](../../games/0100A83022A22000/README.md)).
- **What it found** (the calls themselves are in the entries of their service below):
  - [Pokémon Sword](../../games/0100ABF008968000/README.md) (SDK 7, one boot each): the import list against the hooks and every other game's imports named all of them beforehand: 33 `nn::` imports no host hook names and no other game imports.
  - [13 Sentinels: Aegis Rim](../../games/01003FC01670C000/README.md) (SDK 11).
  - [Monster Hunter Rise](../../games/0100B04011742000/README.md) (SDK 11, one boot each): the import list against the hooks and the other SDK 11 games found most of them before the first boot.
  - [DRAGON QUEST XI S](../../games/01006C300E9F0000/README.md).
  - [Octopath Traveler 0](../../games/01005270232F2000/README.md): the pure computations were the swkbd presets, the web argument constructors, `time::GetDayOfWeek` and the audio resampler.
  - [DRAGON QUEST VII Reimagined](../../games/0100A9D01C446000/README.md) (SDK 19.3.1): the import list against the hooks gave the rest before they were met; the rest fill the game's own structures or sit behind a socket that fails offline.
  - [Pokémon Legends: Z-A](../../games/0100F43008C44000/README.md) (19.3.11): the import list against the hooks (the survey's `nso_syms.py` table, then `main`'s undefined `nn::` symbols that no `HLE_FORCE` names) left 86 candidates; most only fill the game's own structures (error and web argument builders, `prepo` report buffers, `swkbd` configuration, the audio resampler, `nn::async`). The ones that reach a service were hooked before they were met where the answer is clear: `time::ToPosixTime` with an explicit rule, `album::SaveCurrentScreenshot`, `err::ShowApplicationError` and the `ShowShopAddOnContentList(UserHandle)` overload.
  - [STEINS;GATE RE:BOOT](../../games/01008BC024FDE000/README.md) (SDK 20.5.17): `nn::audio::SetAudioOutVolume` ([AudioOut volume kept per output](audio.md#audioout-volume-kept-per-output)) was among `main`'s imports that no host hook names; the others there fill the game's own structures or run in `sdk` (the CPU audio renderer, the swkbd and hid argument builders).
  - [Paper Mario: The Thousand-Year Door](../../games/0100ECD018EBE000/README.md) (SDK 15.3.2): `nn::settings::GetAvailableLanguageCodes` was the one import of `main` that no host hook names and that reaches a service; the swkbd and hid helpers it also imports run in `sdk` or were not called during bring-up. Later play needed the [RAM-disk mount hook](#ram-disk-remount-reports-that-the-name-is-already-mounted).
  - [Catherine: Full Body](../../games/0100BF00112C0000/README.md) (SDK 8.2.1): besides `GetAvailableLanguageCodeCount`, the other imports no hook names run in `sdk` (the `LanguageCode` comparison, `ClockSnapshot`'s constructor and getters, fibers, `NumberLineAllocator`).
  - [Animal Crossing: New Horizons](../../games/01006F8002326000/README.md) (SDK 20.5.4): the clock, region and album calls under their own entries below were found in `main`'s imports before the first boot.
  - [The Great Ace Attorney Chronicles](../../games/010036E00FB20000/README.md) (SDK 10.4.1): listed after its first boot crashed in `oe::DisableAlbumImageTakenNotification`; the calls found are in the entries under `## Display, window and operation mode`, `## File system and save data` and `## Accounts, network, shop and parental controls`.
  - [Big Brain Academy: Brain vs. Brain](../../games/0100620012D6E000/README.md) (SDK 11.4.3).

### A game update imports SDK calls the base game did not

- **Symptom:** a game update aborts at boot where the base game ran.
- **Cause:** the update imports SDK functions the base game didn't. Mario 1.2.1 added 28, among them `nn::nfp` (amiibo, initialized at boot), `pl::IsRunningOnOunce` (is this a Switch 2), `ec::ShowShopApplicationInformationForUpgrade`, `account::PopOpenUsers` and `aoc::CountAddOnContent`.
- **Fix:** diff the undefined dynamic symbols of the two `main` modules before the first run, and read the call sites before choosing answers: Mario only reads the count from `PopOpenUsers` and falls back to `TryOpenPreselectedUser` on 0, and only counts add-on content when running on a Switch 2. The host answers as a Switch 1 with no amiibo and no add-on content (`hle_sdk16.c`, `hle_account.c`, `hle_misc.c`).
- **Found on:** [Super Mario Bros. Wonder](../../games/010015100B514000/README.md) (update 1.2.1).

### Game-linked HIPC clients of system services

- **Symptom:** abort in `sm::Initialize` under `sf::hipc::InitializeHipcServiceResolution`, right after the first frames (from `main+0x5b8198`).
- **Cause:** `main` links its own clients of `olsc:u` (cloud save data backup settings) and `npns` (push notifications), which talk HIPC through `sm` and `svcSendSyncRequest`. For each user the game asks whether backup is on and switches it off where it is (`main+0x2809c8c`); a failed connect aborts as well.
- **Fix:** `hle_sf.c` takes over the SDK's HIPC client entry points (`InitializeHipcServiceResolution`, `ConnectToHipcService`, `SendSyncRequest`, `CloseClientSessionHandle` and the control requests `QueryPointerBufferSize`, `ConvertSessionToDomain`, `DuplicateSession(Ex)`): a service it serves (`olsc:u`) gets a host session, and every request on it succeeds with zeroed output, which reads as backup off for every user. Any other name is refused with a red line, as `sm` refuses a service nobody registered (`npns` was never connected). `DM_SF_TRACE=1` dumps each request.
- **Found on:** [Animal Crossing: New Horizons](../../games/01006F8002326000/README.md) (SDK 20.5.4).

## SDK names that changed between versions

### Older SDK names for the same calls

- **Symptom:** a call the host hooks under its newer name reaches the SDK's own code on an older game.
- **Cause:** older SDKs export other names for the same calls.
- **Fix:** hook both generations. SDK 12 names: `ListAudioDeviceName` / `GetActiveAudioDeviceName`, singular `hid::GetNpadState`, `OpenDefaultAudioOut`. SDK 11 names: `fs::CommitSaveData(mount)` is the older name of `fs::Commit`.
- **Found on:** [Metroid Dread](../../games/010093801237C000/README.md) (SDK 11 names).
- **Note:** overloads change too: SDK 18's `nn::hid::InitializeTouchScreen(int, int)` ([Super Mario Galaxy](../../games/010099C022B96000/README.md), [SDK calls that open a system service through sm](#sdk-calls-that-open-a-system-service-through-sm)), SDK 19's `LoadModule` with one more bool ([`nn::ro` and its port](#nnro-and-its-port)), and `vi::CreateLayer` with the layer's size ([Absolum](../../games/0100A83022A22000/README.md), [`vi::CreateLayer` with the layer's size](#vicreatelayer-with-the-layers-size)).

### SDK 4's `friends::GetBlockedUserList` without a `Uid`

- **Symptom:** abort in `sm::Initialize` under `nn::friends::GetBlockedUserList` after the opening movie.
- **Cause:** SDK 4's overload without the `Uid` (`EPiPNS_7account23NetworkServiceAccountIdEii`), which the host did not take over.
- **Fix:** it reports an empty list with success: the game turns a failure into an error for the error applet (`main+0x8ff9f0`). The overload with a `Uid` keeps reporting a failure, which [DRAGON QUEST XI S](../../games/01006C300E9F0000/README.md) takes as it is ([Account, friends, play data and Nintendo Account calls](#account-friends-play-data-and-nintendo-account-calls)).
- **Found on:** [DARK SOULS: REMASTERED](../../games/01004AB00A260000/README.md) (SDK 4.5.0, the oldest so far; one boot).

### `friends::GetFriendList`, the account-ID overload

- **Symptom:** abort with Result 0xe15 while the game starts, after the SDK tries to connect to `friend:u` itself.
- **Cause:** the SDK has a second `nn::friends::GetFriendList` that lists friends' `NetworkServiceAccountId`s for a `Uid` (`_ZN2nn7friends13GetFriendListEPiPNS_7account23NetworkServiceAccountIdERKNS2_3UidEiiRKNS0_12FriendFilterE`). The host took over only the `Friend` overload, so this one reached the SDK's own client of `friend:u`, which the host does not serve.
- **Fix:** `hle_friends.c` reports an empty list with success. The `Friend` overload reports a failure; this one reports success because that is what the run below had, and whether a failure would also do was not tried.
- **Found on:** [Dying Light Platinum Edition](../../games/01008C8012920000/README.md) (SDK 12.3; `main+0x1e1ce94` while starting), in reported runs on an AYN Odin 3: it boots to its menus.
- **Without a `Uid`:** the same list for the current user (`_ZN2nn7friends13GetFriendListEPiPNS_7account23NetworkServiceAccountIdEiiRKNS0_12FriendFilterE`) reports an empty list and a failure, as the `Friend` overload. Tomb Raider: Definitive Edition (0100092021C80000; GitHub pull requests #1831, #1851) asks for it while starting and did not boot without the hook; with it the game reaches gameplay in the author's runs on a OnePlus Pad 2 (Turnip T30 and Qualcomm's 762.41 driver).

### SDK 12's `friends::GetPlayHistoryRegistrationKey` without a `Uid`

- **Symptom:** `nn::diag` abort with Result `0xe15` (`sm`, not registered) under `nn::friends::GetPlayHistoryRegistrationKey`, right after `[RED] sf: the game connects to service friend:u itself, which the host does not serve`, within a second of the first frames.
- **Cause:** the overload without the `Uid` (`EPNS0_26PlayHistoryRegistrationKeyEb`), which the host did not take over: the SDK's `friends::detail::ipc::Initialize` opened `friend:u` itself.
- **Fix:** `hle_friends.c` takes it over like the overload with a `Uid`, for the user the game starts with (`DM_USER`, else the first): a local key while a co-op node exists, else a failure, as the other friends calls that need the service do ([Account, friends, play data and Nintendo Account calls](#account-friends-play-data-and-nintendo-account-calls)).
- **Found on:** Hotline Miami and Hotline Miami 2: Wrong Number, programs 1 and 2 of Hotline Miami Collection (SDK 12.3.3; both start and play past it).

### SDK 6's `account::OpenPreselectedUser` returns a Result

- **Symptom:** the first loading screen never ends; `DM_FS=1` shows `save:/system` "not found" and no `fs mount save`.
- **Cause:** in SDK 6 `account::OpenPreselectedUser` returns a Result, and the game skips its save mount when it is not 0 (`main+0x53b7e0`). The host's hook returned void and left the handle pointer in w0.
- **Fix:** the hook returns 0 now; SDK 7 and later callers ignore it.
- **Found on:** [Fire Emblem: Three Houses](../../games/010055D009F78000/README.md) (SDK 6.5.0).

## File system and save data

### Directory handle allocation failure

- **Symptom:** the host crashes in `h_fs_OpenDirectory` when its folder-backed directory handle allocation fails.
- **Cause:** `opendir` succeeded, but the following `calloc` of `dirh_t` was dereferenced without a null check. Returning early without cleanup would also leak the already-open `DIR`.
- **Fix:** close the directory on allocation failure, preserve `errno` across cleanup, and return the existing filesystem failure through `err_res` before publishing a handle. The caller's output stays untouched, as on the other failed-open paths. `t_fs_directory.c` injects allocation failure in the real handler, checks the descriptor is closed and the output unchanged, then exercises successful open, count, read and close.
- **Found on:** the [GCC audit in issue #313](https://github.com/seedds/nxnative/issues/313#issuecomment-6523656102), reproduced with a synthetic directory and allocation fault injection; no game-specific failure was reported.

### RAM disk remount reports that the name is already mounted

- **Symptom:** a cutscene aborts with Result `0x7802` (`ResultMountNameAlreadyExists`) on the next `nn::fs::MountRamDisk`.
- **Cause:** the SDK mounted the scratch disk in its own table, while the host handled `Unmount` and saw no matching entry in its table. The SDK still owned the name on the next mount.
- **Fix:** handle the RAM-disk mount with an empty writable host directory in the same table as `Unmount` and the file hooks. Unmount removes only that directory. The directories live in `<temporary storage>_ramdisk`, beside the game's temporary storage rather than in the guest buffer or inside `temp:`, and the first RAM-disk mount of a run removes any a killed run left there.
- **Found on:** [Paper Mario: The Thousand-Year Door](../../games/0100ECD018EBE000/README.md) 1.0.1, during the Chapter 3 Glitz Pit cutscene ([issue #1620](https://github.com/igawa6/peanuts-native/issues/1620)).

### The SDK's own `fs::IsMounted` reads an empty mount table

- **Symptom:** IL2CPP "Could not open …/global-metadata.dat" (then a crash in its logger).
- **Cause:** IL2CPP checks `nn::fs::IsMounted("rom")` before opening; the SDK's own `IsMounted` reads a mount table the host never fills.
- **Fix:** answer from the host's mount table (`hle_fs.c`).
- **Note:** the C library's path checks read the same empty table through `IsPathMounted` ([C library path checks ask the file system's limits](#c-library-path-checks-ask-the-file-systems-limits)).

### File handles with low bits set, and backslash paths

- **Symptom:** a 10-byte read of the wrong RomFS file, then a null pointer at boot; files named `rom:\StartupUI.pak` are not found.
- **Cause:** on Horizon a `FileHandle` is a pointer to the SDK's `FileAccessor`, a heap object, so its low bits are clear, and a game's file device may mask them off (`handle & ~7`) before `ReadFile`. The host's RomFS-image handle kept the entry index in its low bits, so entry 7 was read as entry 0. Separately, Horizon's file system accessor turns every backslash in a path into a slash before it normalizes the path (`FileSystemAccessor::SetUpPath`, on every mount except the PC host's); the host treated a backslash as part of a name.
- **Fix:** the guest gets the host's handle shifted left by 4, 16-byte aligned like an AArch64 heap block (`FH_OUT` / `FH_IN`). Each guest path resolver (`img_path`, `host_path_ex`, `set_guest_name`, `dir_snapshot`) turns backslashes into slashes first, so overlays, `..` and guest names see the same path (`hle_fs.c`; `engine/host/tests/t_fs.c`).
- **Found on:** Metroid Prime 4: Beyond (SDK 19; bring-up in [issue #229](https://github.com/seedds/nxnative/issues/229), from [PR #513](https://github.com/seedds/nxnative/pull/513)); not in the games table yet.

### C library path checks ask the file system's limits

- **Symptom:** Addressables never start (no `StreamingAssets/aa/settings.json` in the `DM_FS=1` output at all), then a null asset crash (`main+0x31100ec`).
- **Cause:** Unity 2022's C# file API reaches the SDK's C library, not `nn::fs`: `File.Exists` → `SystemNative_Stat` → `stat` = `open` + `fstat` + `close` (`sdk+0x948b0`). nnmusl's path check (`sdk+0x904e0`, then the converter `sdk+0x8ef50`) asks `nn::fs::IsPathMounted`, `GetPathLengthMax`, `GetUtf16PathLengthMax`, `GetEntryNameLengthMax` and `GetUtf16EntryNameLengthMax` before it calls `nn::fs::GetEntryType` / `OpenFile`, and the SDK's own versions read the empty mount table (`IsPathMounted` false; the next one aborted with Result 0x35f202).
- **Fix:** the host answers them from its mount table, with Horizon's 0x300-byte limits and no UTF-16 limit (`hle_fs.c`). The path .NET builds is `/rom:/…`; nnmusl's converter turns it back into `rom:/…`.
- **Found on:** [Ace Attorney Investigations Collection](../../games/010005501E68C000/README.md) (1.0.0.2, SDK 17.5.3, Unity 2022.3 IL2CPP).
- **Note:** armyja's fork (GitHub issue #18) patched the managed stat wrappers by address instead; these hooks need no per-build table.

### Paths with `.` and `..` components

- **Symptom:** an Atk task aborts in a `switch` default (`UnexpectedDefaultImpl`, then `AbortImpl`) while a stream sound loads.
- **Cause:** the stream path was `rom:/system/snd/../../sounds/streams/…`, and the host answered "not found" for any `..` component. Horizon's path normalizer resolves `.` and `..` lexically and fails only above the mount root.
- **Fix:** `host_path_ex` now does the same (`norm_rest` in `hle_fs.c`).
- **Found on:** [Metroid Dread](../../games/010093801237C000/README.md) (`main+0x1225a8c`).

### RomFS lookups on large directories

- **Symptom:** a long black screen at boot with nothing in the log (Engage: about 17 s on the Mac, 32 s on an iPhone); sampling the process (`sample <pid> 3`) shows `getxattr` under `path_component` at the top of stack.
- **Cause:** the game is walking RomFS, and every path component scanned its whole parent directory. That scan maps the game's case-sensitive names onto APFS, so it calls `getxattr` on each entry, and Engage has directories of 38,000 files. The rest of the time was the listing itself: `ReadDirectory` called `stat`, `getxattr` and a failing `fopen("<file>.holes")` for every entry.
- **Fix:** read-only mounts now use a per-directory name index built at the first lookup (`dir_index_get` in `hle_fs.c`), which also speeds up every file Wwise opens during play. In listings, now only `.dm-case-*` names (the only ones that carry the xattr) read it, directories take their type from `d_type`, and files use `fstatat` / `openat` relative to the directory.
- **Found on:** [Fire Emblem Engage](../../games/0100A6301214E000/README.md): with the name index the first frame came at 5.7 s on the Mac; with the listing fix too it comes at 1.8 s on the Mac (9.9 s → expected about 3 s on an iPhone), and the opening movie starts at 7 s instead of 49 s.

### ReadFile into write-protected texture pool pages

- **Symptom:** `[RED] fs ReadFile into … failed at +0 (EFAULT): VM region … protection 1`, now and then.
- **Cause:** the destination was texture pool memory, which the dirty-page tracker write-protects after each upload (`nvn_dirty.c`). `ReadFile` lifts the protection first (`dm_guest_write_prepare`), but the graphics layer can protect the pages again before `pread` writes them, and a system call gets EFAULT where a plain write would fault into the tracker's handler; at 60 fps uploads come twice as often.
- **Fix:** on EFAULT the host now prepares the rest of the buffer again (unprotect, mark dirty, so the texture is uploaded again) and reads on, up to eight times (`h_fs_ReadFile`; the first case is logged, `[fs] ReadFile … prepared again`).
- **Found on:** [Monster Train 2](../../games/010051701FB46000/README.md) at 60 fps: two runs in three as the route map loads, never at 30 fps.
- **Check:** four runs at 60 fps: one retry, no failed read.

### ReadFile into guest memory given back from placed GPU memory (zone load freeze)

- **Symptom:** the loading screen never ends when entering or leaving a zone (Breath of the Wild shrines): the logo stays half drawn and the save icon spins. The log ends with `[RED] fs ReadFile into … failed … (EFAULT): VM region … protection 1` and `fs pread fd failed errno=14`, between two `placed memory: N give-backs` lines, after tens of saves that all committed.
- **Cause:** two faults together. (1) `unplace()` in `vka_mem.c` read the protections of a segment before `swap_begin`, made it read-only, and put the old protections back at the end, without holding the dirty tracker (`nvn_dirty_hold`) as `place()` does; a protection the tracker changed in between was undone, so pages could stay read-only for good (`protection 1`). (2) `h_fs_ReadFile` counted every `EFAULT` of a read against its eight retries, so a read of several MiB that met more than eight short give-back swaps, each of which made progress, failed.
- **Fix:** `unplace()` waits for the GPU first (the replay thread protects pages while fences advance), copies the holes inside the segment, then holds the tracker from reading the runs to `swap_end`. `h_fs_ReadFile` resets its retry count whenever `pread` makes progress, so only eight failures in a row at one offset fail the read.
- **Found on:** [Breath of the Wild](../../games/01007EF00011E000/README.md): zone and shrine loads on a Thor, two logs ending in the read above. The code was in the first import of Banana Native (`11ae83f3`), and the freeze was also seen on 0.1.9 and earlier.
- **Check:** `t_fs` reads 52 KiB through twelve `EFAULT`s that each made progress (reads in full), and fails after eight in a row without progress. On a device the fix build loaded shrines and zones without the freeze.

### File-not-found noise from optional paths

- **Symptom:** `fs … not found` lines with `DM_FS=1`.
- **Cause:** games probe many optional paths (debug parameters, other-language voice files).
- **Note:** only a missing file followed by a failure matters.
- **Found on:** every game (general).

### Directory, file data cache and save-thumbnail calls

- **Symptom:** a missing `fs::DeleteDirectory`; undefined `nn::fs::` / `nn::account::` imports with no hook, found from the import list ([Listing a game's unhooked imports before they are met](#listing-a-games-unhooked-imports-before-they-are-met)) before they were met.
- **Fix:** hooked: `fs::DeleteDirectory` (an empty directory), `fs::CleanDirectoryRecursively`, `fs::RenameDirectory` (done as `RenameFile`); `fs::EnableGlobalFileDataCache`, `fs::DisableGlobalFileDataCache`, `fs::EnableIndividualFileDataCache` / `DisableIndividualFileDataCache`; `account::StoreSaveDataThumbnailImage` / `DeleteSaveDataThumbnailImage` (nothing kept) (`hle_fs.c`, `hle_account.c`).
- **Found on:** [Metroid Dread](../../games/010093801237C000/README.md) (SDK 11: `fs::DeleteDirectory` was missing); [13 Sentinels: Aegis Rim](../../games/01003FC01670C000/README.md) (SDK 11: `CleanDirectoryRecursively`, `EnableGlobalFileDataCache`); [DRAGON QUEST XI S](../../games/01006C300E9F0000/README.md) (SDK 7.3.2: `DisableGlobalFileDataCache`); [The Great Ace Attorney Chronicles](../../games/010036E00FB20000/README.md) (SDK 10.4.1: `RenameDirectory`, the thumbnail calls), [Big Brain Academy: Brain vs. Brain](../../games/0100620012D6E000/README.md) (SDK 11.4.3: the individual file data cache).

<!-- the SD card for mods with code -->
### A mod's code mounts the SD card

- **Symptom:** a mod with code (an exlaunch module, a Skyline plugin) finds none of its own files and settings: Cobalt for Fire Emblem Engage reads its mods from `sd:/engage/mods` and writes `sd:/engage/config`, and its plugins (`.nro` files among those mods) fail to load.
- **Cause:** `nn::fs::MountSdCardForDebug` and `MountSdCard` had no hook, so the SDK's own code answered them, and the host's `nn::ro::LoadModule` finds an NRO only among those rewritten at the build, which were the ones the game's NRRs list.
- **Fix:** both mount `DM_SDCARD`, the game's own `sdcard` folder (the Android launcher: beside its mods), which takes the writes, with the SD card files of the mods that are on read first (`DM_SDCARD_OVERLAY`, `mount_rom_ex`'s `rom` 2, as `DM_ROMFS_OVERLAY`); their folders are made in `DM_SDCARD` at the mount, so the game can create files under them. A write never changes a mod's file: a write-open of a file only a mod has copies it into `DM_SDCARD` first, and from then on the game reads its own copy (`sd_copy_up`, copied under a temporary name and renamed, so a killed copy never hides the mod's file). Creating a file or folder the game sees, a mod's too, answers already exists, as on a console. There is no layer that hides a mod's file: deleting or renaming a file only a mod has answers not found; once the game has its own copy of a mod's file, that copy wins over a later update of the mod and stays when the mod is turned off; and a folder the game deleted makes a later write-open of a mod's file inside it fail with not found. A mod's folders beside `atmosphere/` are its SD card files (`dev.peanuts.mods.ModImporter`), and the build with mods rewrites the `.nro` files among them and in its `romfs/skyline/plugins` (`pack_android.py --mod-nro`), listed in the pack's `nro.tsv` after the game's own, so `LoadModule` finds them by the bytes the mod reads from the card.
- **Found on:** [Fire Emblem Engage](../../games/0100A6301214E000/README.md) with Cobalt 1.31.0, from its files (one exlaunch module, its loader reads `sd:/engage/mods/<mod>/*.nro`); not run on a device yet.

### `fs::Commit` with a list of mounts

- **Symptom:** the SDK's own code opened fsp-srv and aborted, leaving the save writes uncommitted.
- **Cause:** `fs::Commit(const char* const*, int)`, the mount-list overload, had no hook.
- **Fix:** the host commits the list as one transaction when every name is the same host save; cache and temporary storage in the list are skipped (their writes are already on disk, as for the single-name `Commit`), and a list of two separate saves is refused without committing either.
- **Found on:** [Animal Crossing: New Horizons](../../games/01006F8002326000/README.md) (PR #25).
- **Note:** SDK 11's `fs::CommitSaveData(mount)` is the older name of `fs::Commit` ([Older SDK names for the same calls](#older-sdk-names-for-the-same-calls)); `fs::Commit` with a `CommitOption` is under [Device save data on the account save's directory](#device-save-data-on-the-account-saves-directory).

### Save-write failures stay with their backing transaction

- **Symptom:** a failed write in one independent save can make another save's next `Commit` fail and discard its successful changes; the damaged save may then commit its truncated working file.
- **Cause:** the host used one process-wide failure marker, consumed by whichever save committed first.
- **Fix:** each canonical backing save owns its failure state. Open file handles retain that transaction identity, aliases share it, and each commit waits for in-flight writes or size changes to its backing save before consuming or restoring its failure marker (`hle_fs.c`). Concurrent first writes initialize the shared failure-injection settings with `pthread_once`.
- **Check:** `t_fs_commit_list` injects write failures after truncation in either of two independent saves, verifies that the other save commits its changes, and checks failure propagation through aliases, rename failure handling, and a failed recovery clone. It blocks writes and size changes through an alias while another save commits, then verifies that both Commit ABIs wait for the affected I/O and refuse its failure. `make -C engine/host/tests GAME=<title ID> fs-tsan` also checks concurrent first writes and failed file I/O concurrent with mounting another alias.
- **Found on:** the [two-save host regression](../../engine/host/tests/t_fs_commit_list.c). [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) uses independent device and account saves.

### A save folder that cannot clone directories

- **Symptom:** `[RED] save transaction: cloning the work directory failed (…, errno=45)` when the save folder (`DM_SAVE`) is on an external drive, then a read-only save mount and every save write failing (South Park: `profile.sys`); now the line reads `the save folder's filesystem cannot clone directories (save transactions need APFS …)`.
- **Cause:** a save transaction clones the committed folder into its work folder with `clonefile` and publishes a commit with `renamex_np(RENAME_SWAP)`. Both need APFS: on HFS+ and exFAT disk images both fail with `ENOTSUP` (45), and neither format advertises `VOL_CAP_INT_CLONE` or `VOL_CAP_INT_RENAME_SWAP`, so copying the files instead of cloning them would still leave no atomic commit. The host already failed safely (the committed save mounted read-only, the iOS front end told); the line did not say why. The apps' own save folders are on APFS (the Mac app's `~/Library/Application Support/nxnative/<title ID>/save`, the iOS app's `Documents/save`); only a `DM_SAVE` set by hand or a development run's work folder can be elsewhere.
- **Fix:** `hle_fs.c` names the cause when `clonefile` returns `ENOTSUP`: set `DM_SAVE` to a folder on an APFS volume (the RomFS and shader libraries may stay on the other drive). Recursive deletes (`rm_tree`, `CleanDirectoryRecursively`) now take each entry's type from `lstat`, not `d_type` (which a filesystem may report as unknown), unlink a symlink without entering it, and refuse a symlink given as the tree itself; a commit whose leftover `.new` cannot be cleared is refused with its own red line instead of failing in the clone.
- **Check:** `engine/host/tests/t_fs.c` section 8 makes `clonefile` fail with `ENOTSUP` (read-only mount, one front-end notice, committed save unchanged, writable again once cloning works) and deletes save folders holding a symlink to a folder outside the save (the target keeps its files).
- **Found on:** South Park: The Fractured But Whole 1.05, whose port is [PR #662](https://github.com/seedds/nxnative/pull/662) (not yet in the games table): a development Mac run with its save folder on a Journaled HFS+ external drive.

### New save folders on Android shared storage

- **Symptom:** Android, save on `/sdcard` (`/storage/emulated/0/Switch2/saves/<id>`): the first commit succeeds, then `fs mkdir name …/<id>.work/0 failed errno=95` and the game's saving icon spins forever while play goes on. Only a save that does not yet have the folder (a new game) hits it.
- **Cause:** after `mkdir` / file creation the host clears a stale guest-name xattr (`set_guest_name`, `hle_fs.c`) and accepts only "no such attribute" as success. Android's shared storage is FUSE and keeps no `user.` attributes: `lremovexattr` answers `EOPNOTSUPP` (95), so `CreateDirectory` failed.
- **Fix:** `plat_android.c` reports `EOPNOTSUPP` from `getxattr` / `removexattr` as `ENODATA` (`PLAT_ENOATTR`): on a filesystem with no attributes, none is present, as `plat.h` promises. Setting one still fails; FUSE `/sdcard` is case-insensitive, so two guest names differing only in case (a `.dm-case-N` alias, which needs the attribute) still cannot be created there (open; no game has needed it).
- **Found on:** [Donkey Kong Bananza](../../games/040074A01BF12000/README.md) on Android, a new game in the play app (its save had only `config.sav`); the test seed already had the slot folder `0`.

<!-- commits keep the save folder (#485) -->
### Commits keep the Android save folder itself

- **Symptom:** (Android) a folder sync tool (Syncthing) watching `files/saves/<id>` never sees a save the game made; the files reach the other device only at its next full rescan (hourly by default). The log reads `save commit #N: …/<id>.work swapped atomically into …/<id>`.
- **Cause:** a commit swapped `<id>.new` and `<id>` with `renameat2(RENAME_EXCHANGE)` where the filesystem had it (app-private ext4 / f2fs). That gives `<id>` a new inode; an inotify watch stays on the old one, which the commit then deletes, so the tool hears nothing.
- **Fix:** `plat_rename_swap` (`plat_android.c`) brings `<id>` to the new version in place on every filesystem, with the roll-forward journal shared storage already used (`.pend1`: delete what the new version lacks; `.pend2`: rename its files over the old ones, each rename atomic; the launcher's restore, [Save backups](../development/android/TESTING.md#save-backups), keeps the same format). The folder stays, each file arrives as a rename into it, and a crash still leaves the old version or the new one. The work folder's reclone after a failed save write takes the same path. A commit that fails after its journal marker (a full disk, an I/O error in stage 2) keeps `<id>.new`: `plat_rename_swap` returns -2, and the next commit or mount finishes it (`plat_swap_recover`) before anything clears `.new`. Stage 2 also gives each folder the new version's mode and attributes (a `.dm-case-N` folder's guest name), which the directory exchange used to carry. Save sync's pull (`save_sync.c`) copies this device's save to its backup before the update, since nothing of it is left in the copy, and stages the cloud's save as `<id>.new`.
- **Check:** `packer/tests/test_android_saves.py` `HostSwap` commits a version with a subfolder and a removed file and checks the folder's inode, its files, and that no marker stays. `test_failure_after_the_marker_keeps_the_copy` stops a commit after its marker and checks that the marker and the copy stay and that the recovery finishes it; `test_folder_mode_follows_the_new_version` checks a folder's mode.
- **Found on:** [The Legend of Zelda: Link's Awakening](../../games/01006BB00C6F0000/README.md) on Android 13 (Snapdragon 8 Gen 2), saves synced with Syncthing ([issue #485](https://github.com/igawa6/peanuts-native/issues/485)).

### Commits on a volume that folds case copy only what changed

- **Symptom:** (Android) with the save on shared storage, an SD card or a picked saves folder, the game stops for many seconds at every save, longer as the save grows: Tears of the Kingdom, 636 files, waited 23 to 25 s at each photo (`save commit #N: … (clone + swap 25540851 us, …)` for four changed files), with hundreds of MediaProvider `Deleted 1 … items` lines some 30 ms apart.
- **Cause:** `plat_clone_changed` (`plat_android.c`) gave a volume that folds case a full copy of `.work` at every commit, and the swap then moved every file into the save; since each file over a file goes in two renames and an unlink (the old one aside, `.dm-old-<name>`), that is some three FUSE operations a file. The full copy was there because `lstat` on such a volume finds `save.dat` for `SAVE.DAT`: a name differing only in case was taken as unchanged, listed in `.dm-keep`, and stage 1 deleted the old name, losing the file.
- **Fix:** such a volume takes the delta copy too, each name of `.work` checked against the old copy's folder listing exactly (`names_load`, `names_has`); only a name that matches an old one only by case makes that commit a full copy (`save commit: … has a name that differs from the save's only in case: a full copy`). A changed file still gets the commit's time, an unchanged one keeps its own.
- **Check:** `packer/tests/test_android_saves.py` `test_case_folding_volume_copies_only_changes` (unchanged files keep their inodes on a simulated folding volume) and `test_name_differing_only_in_case_gets_a_full_copy` (the case-only rename keeps the file); each fails on the code before.
- **Found on:** [The Legend of Zelda: Tears of the Kingdom](../../games/0100F2C0115B6000/README.md) 1.4.3 on a Retroid Pocket 6 (QCS8550, Android 13), its save in a picked folder on shared storage: 25.5 s per photo before, 1.1 to 1.4 s per commit after.

### Save data size queries

- **Symptom:** SIGSEGV at address 0 in `nn::fs::GetSaveDataSizeMax`, about 13 minutes into a new game.
- **Cause:** Unreal's save system asks before its first save; the SDK's version reads the fsp-srv object the host never made.
- **Fix:** it reports 256 MB of data and journal, as `GetSaveDataSize` does (`hle_fs.c`). `fs::GetCacheStorageSize` and `fs::GetFreeSpaceSize` give the same answers. Also hooked: `fs::GetSaveDataSize` / `ExtendSaveData` and the one-argument `fs::MountCacheStorage`.
- **Found on:** [Octopath Traveler 0](../../games/01005270232F2000/README.md) (`GetSaveDataSizeMax`, `GetCacheStorageSize`, `GetFreeSpaceSize`, found by the import list); [Monster Hunter Rise](../../games/0100B04011742000/README.md) (SDK 11: `GetSaveDataSize`, `ExtendSaveData`, `MountCacheStorage`).

### Cache storage and other titles' save data

- **Symptom:** each aborted in `sm::Initialize` or read a null applet proxy, one per boot.
- **Cause:** SDK 20 file system calls that reach a service.
- **Fix:** cache storage: `OpenCacheStorageList` / `ReadCacheStorageList` report none, `CreateCacheStorage` / `MountCacheStorage` use a host folder beside the temporary storage. `fs::IsSaveDataExisting(ApplicationId, Uid)` for another title (it asks for Breath of the Wild's save: none) and `MountSaveDataReadOnly`.
- **Found on:** [The Legend of Zelda: Tears of the Kingdom](../../games/0100F2C0115B6000/README.md) (1.4.3, the same `sdk` build as Breath of the Wild 1.9.0).

### Read-only mount of this program's save data

- **Symptom:** every launch repeats first-boot setup (such as the EULA) and character select shows all 30 slots as `?` (neither base nor DLC characters unlock), with `[RED] fs read-only mount of another program's save data save: program 01002c000b552000, the host has none` in the log.
- **Cause:** `nn::fs::MountSaveDataReadOnly` (`hle_fs.c` `h_fs_MountSaveRO`) returned `ResultTargetNotFound` (`0x7d402`) unconditionally as if every call targeted another title, even when `app` was `0` or the running title's own `DM_GAME_PROGRAM_ID`.
- **Fix:** when `app` is `0` or `DM_GAME_PROGRAM_ID`, `h_fs_MountSaveRO` mounts `user_save_dir(uid)` read-only via `mount_ex(name, dd, 1, 0, 1)` (`RES_TARGET_NOT_FOUND` if the save folder does not exist yet), and `h_fs_SaveExisting` also maps `app == 0` to `DM_GAME_PROGRAM_ID`. Only other `ApplicationId` values still return `RES_TARGET_NOT_FOUND` with `[RED]`. Test: `engine/host/tests/t_fs.c`.
- **Found on:** Taiko no Tatsujin: Drum 'n' Fun! (`01002C000B552000`, Android, Retroid Pocket G2).

### Device save data on the account save's directory

- **Symptom:** the island lives in device save data, which the host did not mount.
- **Cause:** 3.0.3's `main` mounts no account save data; the island is in device save data (`MountDeviceSaveData`, `GetDeviceSaveDataSize`, `ExtendDeviceSaveData`).
- **Fix:** the host gives device save data the account save's host directory and transaction (one player). A second mount name over a save already mounted now shares that mount's transaction (`mount_ex`); it used to clone the committed directory again, over the first name's pending writes. Also `fs::Commit` with a `CommitOption` (its one flag clears the restore flag) and `GetSaveDataRestoreFlag` (never restored from a backup).
- **Found on:** [Animal Crossing: New Horizons](../../games/01006F8002326000/README.md) (3.0.3, SDK 20.5.4).
- **Note:** a game whose `main` imports `MountSaveData` too gets its device save as a save of its own ([Device and account save data as two saves](#device-and-account-save-data-as-two-saves)).

### Device and account save data as two saves

- **Symptom:** every boot asks to pick a Mii again (`DM_FS=1`: `UserSave:/userdata.dat` not found although the host save has it).
- **Cause:** the game mounts `CommonSave` with `MountDeviceSaveData` and `UserSave` with `MountSaveData(uid)` (`main+0x8b0c84`), two saves on Horizon; the host made device save data the account save (for Animal Crossing: New Horizons, which mounts only device save data), so both names shared one directory. At boot the save manager deletes `CommonSave:/userdata.dat` (`main+0x8b1910`, through its file device's `DeleteFile`, `main+0x633afc`; a probe there with `@*x1+8` shows the name) and commits, and in the shared directory that was the account save's own file.
- **Fix:** a game whose `main` imports `MountSaveData` too gets its device save as `<DM_SAVE>_device`, a transaction of its own (`hle_fs.c`); of the games on hand only this one imports both, so Animal Crossing's islands stay where they are.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) (4.0.0, SDK 4.4.0; one boot).

### More than one user, each with a save of its own

- **Symptom:** a game that keeps a save per user cannot add one: its "new save file" asks the user selector for a user without a save, and the host had one user, who has one (Super Mario Bros. Wonder's save files).
- **Cause:** the host had one fixed user (`hle_account.c` `k_uid`): every account list held it, `ShowUserSelector` returned it, every save mount went to `DM_SAVE` whatever the Uid, and `IsSaveDataExisting` said yes for every user.
- **Fix:** the users come from the front end: `DM_USERS` (each user's Uid as 32 hex digits and its name, percent-encoded) and `DM_USER` (the preselected user). The account calls list them; `GetNickname` gives each its name; the preselected and last-opened user is `DM_USER`. `ShowUserSelector` leaves out the Uids the game's `UserSelectionSettings` lists (8 at offset 0), takes the one user left when it may skip (offset 0x80), and otherwise asks the front end (`front_user_select`: the Android launcher's picker, `UserPicker.java`); a cancel returns the console's 2124-0001, and a front end without a picker gives the preselected user, as before. The first user keeps the fixed Uid and its save, `DM_SAVE`; another user's save is `<DM_SAVE>_user_<uid>`, made by `EnsureSaveData`, and `IsSaveDataExisting` says yes for it only once made (`hle_fs.c`). With more than one user, `Unmount` frees a save's mount name (its uncommitted writes dropped, as on Horizon): the mount table was permanent, so a game that unmounts `save` and mounts it again for another user kept the first user's save under the name, and every user's save file was the first user's (the first try on Wonder). The next save mount takes the freed table entry again (unless another mounted name still shares its transaction), so a game that mounts and unmounts its save again and again does not fill the table ("mount table full"). With one user `Unmount` keeps the save's entry as it always did: every mount names the same save, and writes not yet committed are kept, as in every earlier run; it only lets the name be mounted again ([A save mount name is held until `Unmount`](#a-save-mount-name-is-held-until-unmount)). A save mounted under a name that still holds another save, with no `Unmount` between, logs a `[RED]` line. Non-save mounts are freed by `Unmount` regardless of user count. Save sync (`DM_SAVE_SYNC`) covers the first user's save only. Without `DM_USERS` nothing changes: one user, named `Player`. The Android launcher's Settings › Users adds, renames and removes users and picks the one games start with (`Users.java`, `UsersUi.java`). <!-- #528 -->
- **Check:** on Wonder's Switch 2 Edition the second user's save folder was made and mounted, and was the first user's until `Unmount` freed the name; with that, not yet run. The `UserSelectionSettings` layout (the 8 Uids, the skip flag at 0x80) is the console's as documented, not yet read from a game's code.
- **Found on:** [Super Mario Bros. Wonder](../../games/010015100B514000/README.md): its save files are per user (asked for on its Switch 2 Edition).

<!-- the users' profile pictures -->
### Users' profile pictures

- **Symptom:** a game that shows the user's picture (`account::LoadProfileImage`, for a save slot or a player card) shows none, or its own placeholder; a game that decodes it without checking the result aborts (Burnout Paradise Remastered, after its intro movie: `Break` in `nn::image::JpegDecoder::Decode`, #2046).
- **Cause:** the host kept no profile pictures: `LoadProfileImage` failed for every user. On the console every user has a picture, so a game may take the load for granted: Burnout (SDK 9.3.0, `main+0x410b04`) ignores the Result and hands the empty buffer to `JpegDecoder`.
- **Fix:** `hle_account.c` gives the picture of the user asked for from `DM_USER_IMAGES/<uid>.jpg`, the 256 x 256 JPEG the console keeps for each user; a file larger than the console's 128 KiB, not a JPEG, or one a game's `nn::image::JpegDecoder` may refuse (not baseline, not 8-bit, not 256 x 256, neither one nor three components: `user_image_why`) is refused with a red line. A user without a file (or with a refused one) gets a built-in default picture, a 256 x 256 baseline JPEG of one grey (667 bytes, `k_default_image`), as every console user has one; only a Uid that is not one of the users still fails. `engine/host/tests/t_account.c` checks the three cases and each kind of refused file. The Android launcher writes the files from Settings › Users (`dev.peanuts.users.UserImages`): one of the player's Miis or one of the firmware's own pictures (system data AvatarImage `010000000000080A`, `chara/*.szs`, read by the importer with the shared fonts) on a background colour; `dev.peanuts.build.GameEnv` sets `DM_USER_IMAGES` when the folder exists.
- **Check:** with two users and a picture for one, `DM_USERS`, `DM_USER` and `DM_USER_IMAGES` reach the host (Pokémon Legends: Z-A, AYN Thor, 2026-11-21). Burnout Paradise Remastered calls `LoadProfileImage` at boot: with a picture set in Settings › Users it played about 9 minutes (Retroid Pocket G2, Turnip T30, 2026-12-06, its note); with no picture, so with the default one, and with a Mii or the Yoshi picture, it reached the menus at 60 fps with no `Break` (Retroid Pocket G2, Turnip 27.0.0-R2, the runs of pull request #2584).

### A save mount name is held until `Unmount`

- **Symptom:** a game's save files come out corrupt: one save file holds another's bytes, and the game reports corrupt save data at its next load.
- **Cause:** on Horizon a mounted save name stays taken until the game unmounts it, and a second `MountSaveData` of it fails with `0x7802` (`ResultMountNameAlreadyExists`). Games rely on that to run their save jobs one at a time: DOOM Eternal's each mount `savedir`, retry every 100 ms while the mount fails, and serialize into one buffer they share. The host answered the repeat mount of a save name with success, so an autosave and a profile save ran at once and one file was written with the other's bytes.
- **Fix:** a save mount (`MountSaveData`, `MountDeviceSaveData`) holds its name (`mount_t.held`, `hle_fs.c`) until `Unmount`; a save mount of a held name returns `0x7802`. The mount table entry stays as before: with one user `Unmount` keeps it and its uncommitted writes, and the next mount of the name takes it again. Every game.
- **Found on:** DOOM Eternal (`0100B1A00D8CE000`), on an Adreno 840 phone: the autosave file held the profile save's first 135,643 bytes, both written from one buffer by two save jobs at once. With the name held, one run: the two jobs ran one after the other and each file held its own bytes; more save cycles not yet checked.
- **Check:** `t_fs` section 9: a second save mount of a held name fails with `0x7802`, the name mounts again after `Unmount` and is held again, with one user and with two.

<!-- Import save from an emulator's save folder (#375) -->
### A save imported from an emulator's folder: the game starts with no save

- **Symptom:** after Import save… › A save folder with a Switch emulator's folder picked (Eden's), the import says it is done, but the game starts as a new game at every start.
- **Cause:** the launcher took the picked folder as the save itself. An emulator keeps every game's save in one tree, `[nand/]user/save/0000000000000000/<user, 32 hex digits>/<title ID>/`, so a user's folder, or the tree above it, became the game's save folder with the other games' folders (or `user/`, `system/`) at its top, and the game found no file of its own there.
- **Fix:** `EmulatorSave` (launcher) lists the picked folder where it is (`scan`, through the provider), copies of an emulator's tree only the folders named by the game's title ID (`SaveUi.emulatorCopy`), and restores from the one user's folder found, or the one the player picks when several users have one (newest first, with files, size and time). A tree with other games' folders alone, or with only this game's device save (the all-zero user's) or an empty folder of it, is refused with the folder to pick; anything else is taken as the save, as before.
- **Check:** on an AYN Thor with Eden's whole save folder picked (434 files, 170 MB, two users with a save of Breath of the Wild): 120 files and 15 MB copied, both users listed, the restored save the same as the emulator's (md5 of each file). The refusals are checked on the JVM (`tests/test_emulator_save.py`), not on a device.
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) and Tears of the Kingdom, saves from Eden.

### System data stand-in for the MiiModel archive

- **Symptom:** abort in `fs::detail::GetFileSystemProxyServiceObject` under `fs::QueryMountSystemDataCacheSize` (`main+0x8f23bc`).
- **Cause:** the game mounts system data 0100000000000802, MiiModel, as `MiiResource:` and reads `NXTexture{Low,Mid}{Linear,SRGB}.dat` and `Shape{Mid,High}.dat` whole; the SDK's Mii rendering is linked into `main` (`main+0x8f1400`–`+0x8fc000`).
- **Fix:** firmware content is not the host's to ship, so the host writes a stand-in of the same layout with every part empty (`dm_mii_standin` in `hle_mii.c`, mounted by `hle_fs.c` `MountSystemData`; any other system data answers "target not found"). Heads build and draw nothing; bodies and favourite colours show.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) (4.0.0, SDK 4.4.0; one boot).
- **Note:** the layout as the code reads it: texture file +0xc the largest decompressed size of each of 11 part kinds, +0x38 their alignments, from +0x64 one 0x1c-byte entry per part (offset, size, stored size, 4 zlib parameters, then width, height, format, mips); shape file +0xc / +0x3c the same for 12 kinds, from +0x6c one 0x58-byte entry per part (offset, size, stored size, parameters, five vertex attribute offsets and sizes, index offset and byte size, bounding box), then hair (132 × 0x48, +0x12704) and faceline (12 × 0x24, +0x14c24) transforms. A texture of size 0 is skipped (`main+0x8faaf4`); shapes cannot all be absent, because the faceline is drawn without a check (a null buffer read at `main+0xa690d0` under `main+0x8286c4`), so every shape entry points at one shared mesh of one vertex and the triangle (0, 0, 0), 32 bytes of zeros in a stored zlib block. The largest sizes must not be 0: they size the model's memory pool (`main+0x8f2e6c`), whose alignment is the first one. The Mii database itself: [Mii database answered by the host](#mii-database-answered-by-the-host).

### Save-sync metadata errors close the temporary file

- **Symptom:** a failed write of `<DM_SAVE>.sync.tmp` leaks its stream, and the diagnostic can report a cleanup error instead of the write error.
- **Cause:** `write_base` short-circuited `fprintf`, `fclose` and `rename` in one condition. A failed write skipped the close; `unlink` could then replace `errno` before logging.
- **Fix:** always close an opened stream, preserve the first write/close/rename error, and rename the temporary file only after both writing and closing succeed. Cleanup leaves the previous sync metadata in place.
- **Found on:** static analysis reported in [issue #313](https://github.com/seedds/nxnative/issues/313#issuecomment-6543080671); reproduced without game files.
- **Check:** `t_save_sync_metadata` injects open, write, close and rename failures into the production writer, including simultaneous write/close failures and cleanup changing `errno`. It checks descriptor closure, preservation of existing metadata, diagnostics and a successful replacement. No cloud service or gameplay validation is claimed.

## Add-on content

### Add-on content from `DM_AOC_DIR`

- **Symptom:** DLC the player owns is not unlocked.
- **Fix:** the host reports add-on content from `DM_AOC_DIR`, one numbered folder per DLC index (title ID − base − 0x1000) holding that DLC's RomFS. `build_ipa_from_nsp.py` packs the dump's DLC (`dlc/<DLC title ID>/<n>/romfs`) into one image per index, `build_ipa.sh` copies them to `<App>/aoc/`, and the app sets `DM_AOC_DIR`. `aoc::CountAddOnContent` / `ListAddOnContent` report those indices (`hle_misc.c`), and `fs::MountAddOnContent` mounts the folder read-only (`hle_fs.c`). D2R keeps its fixed `{1}` without `DM_AOC_DIR`; `DM_AOC_OWNED=0` reports none.
- **Found on:** [Fire Emblem Engage](../../games/0100A6301214E000/README.md): its two DLC packages each hold one empty marker file (`e0`, `h0`), and the content is already in update 2.0.0. `DLCManager.RefreshHasList` marks a content owned when its mount succeeded (probe `main+0x29f3c88`).

### Owned add-on content lists beyond 64 entries

- **Symptom:** some owned DLC is missing, and `aoc: reporting` stops at 64 add-on contents.
- **Cause:** `hle_misc.c` stored only 64 indices and stopped reading `DM_AOC_DIR` when that array filled, before sorting. The omitted indices depended on directory order; its 256-byte log buffer also truncated longer lists.
- **Fix:** the shared array holds 2000 indices, covering the scanner's existing accepted range (1..2000), and a static buffer holds the complete index log without increasing guest-stack use. Folder and `.img` discovery, sorting, deduplication, pagination and `DM_AOC_OWNED=0` retain their behavior. This applies to every game using the add-on content hooks.
- **Open:** the existing 1..2000 acceptance range is retained; it is not established here as Horizon's full legal range. More than 2000 accepted folder/image entries can still fill the array before deduplication, even when their unique indices fit.
- **Found on:** [Super Smash Bros. Ultimate](../../games/01006A800016E000/README.md) (13.0.5, 99 DLC licences; PR #441).

### Add-on content mount cache sized as RomFS working memory

- **Symptom:** SIGSEGV in `crypto::detail::CbcModeAes128Helper::DecryptBlocks` with a null destination (`main+0x8737e8`, right after `aoc:` is mounted).
- **Cause:** the add-on content (0100152000023001: `contents.dat` and `version.txt`, the courses are in the update) is decrypted in `AocHeap`, a 0x3130-byte heap that also holds the mount cache. The host answered `QueryMountAddOnContentCacheSize` with 4 KB, and the 0x1400-byte decryption buffer then did not fit.
- **Fix:** on Horizon the cache is the RomFS's file table as `RomFsFileSystem::GetRequiredWorkingMemorySize` sizes it: both hash tables (4 bytes a bucket, the builder's bucket count) and all directory and file entries (0x18 / 0x20 bytes plus the name, padded to 4), 0x88 bytes for these two files. The host computes that from the folder it mounts (`romfs_work_size` in `hle_fs.c`); `rom` keeps its minimum answer, which is too small rather than too large.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) (4.0.0, SDK 4.4.0; one boot).

### Add-on content queries on a small guest stack

- **Symptom:** SIGBUS in `__vfprintf` under `aoc_load`, from `h_aoc_Count` (a store to `0x…67ff0`, right below a page of the guest thread's stack).
- **Cause:** the first add-on content query lists `DM_AOC_DIR` and logs, a few KB of stack, and the game asks from a thread with little left.
- **Fix:** `aoc::CountAddOnContent` and `ListAddOnContent` run on the big host stack (`HLE_FORCE_BIG`, `hle_misc.c`).
- **Found on:** [Digimon Story Cyber Sleuth: Complete Edition](../../games/010014E00DB56000/README.md) (SDK 6.4.0; one boot).

<!-- unmounting add-on content and non-save mounts -->
### Unmounting add-on content and non-save mounts

- **Symptom:** a game with multiple DLC packs that mounts each add-on under the same mount name (such as `"aoc"`), unmounts it, and mounts the next index only ever sees the first DLC pack (`1.nup:aoc/1`), causing later packs to go undetected.
- **Cause:** `h_fs_Unmount` (`hle_fs.c`) returned early when `dm_account_users() < 2` and only cleared entries with `save != 0`. When the game called `nn::fs::Unmount("aoc")` and then `nn::fs::MountAddOnContent("aoc", 2)`, `mount_ex` saw `"aoc"` still in `g_mnt[]` and returned `RES_OK` without replacing the mount.
- **Fix:** `h_fs_Unmount` now frees non-save mounts (`!save`) regardless of user count once `mount_refs` reaches 0, while preserving single-user save unmount as a no-op; duplicate non-save mounts of the same target increment `mount_refs`, while a different target under an active mount name returns `0x7802` (`ResultMountNameAlreadyExists`). Open image mounts are backed by detached `g_imgs[]` slots with a per-slot lock, atomic refcount, `closing` state, and 16-bit handle generation number so `ReadFile`, `GetFileSize`, and `CloseFile` never contend with `g_path_lock` during Android save copies, unmounted mount slots are freed immediately, and stale or double-closed handles cannot unbalance a reused slot. Freed multi-user save slots with open `g_ftxn` descriptors are also skipped by `mount_ex` until those descriptors close.
- **Check:** `t_fs` section 10 verifies mounting/unmounting multiple DLC folders and RomFS images under `"aoc"`, 520 repeated mount/unmount cycles, detached image lifetime across `Unmount` + remount, duplicate mounts and `0x7802` conflict, handle generation mismatch after slot reuse, failed soft add-on mount cleanup, concurrent `GetFileSize`/`ReadFile`/`CloseFile` while `g_path_lock` is held, and open save-fd slot protection.
- **Found on:** Hyrule Warriors: Age of Calamity (1.3.0, `01002B00111A2000`, [peanuts-native#396](https://github.com/igawa6/peanuts-native/issues/396)).

## Input

### Controller disconnect between style and player lookup

- **Symptom:** clang reports a negative shift in `fill` or `vib_targets` (`hle_hid.c`).
- **Cause:** a style check looked up the connected player, then input or vibration routing looked it up again. A disconnect between the reads made the second result -1, used in `1u << player`.
- **Fix:** look up the player once and derive the style from that same result before constructing the player mask.
- **Found on:** clang static analysis ([issue #424](https://github.com/seedds/nxnative/issues/424)); no gameplay failure reported.

### Gamepad axes batched to the display frame on Android

- **Symptom:** (Android) a controller "lags sometimes": sticks, triggers and a DualShock's d-pad answer later than its buttons, more so while the launcher's main thread is busy.
- **Cause:** Android batches joystick motion events (`ACTION_MOVE` of `SOURCE_JOYSTICK`: sticks, triggers, hat axes) and hands them to the window at its next frame (Choreographer's input callback), so an axis change reached `onGenericMotionEvent` and the host (`Native.axes` → `dm_pad_set_player`) up to one display refresh late, later when the main thread was busy at that frame. Key events (buttons) are not batched. The host itself adds nothing: the state is published as it arrives and the game reads the newest at its own input read (`hle_hid.c` `fill`; press edges latched until that read), as Horizon's HID hands over its newest sample. The rest of the latency is the game's: it reads input once a frame, so a long frame delays its next read by the frame's length.
- **Fix:** (2026-11-10, not yet phone-checked) `GameActivity.onWindowFocusChanged` asks the window's root for unbuffered dispatch of the joystick source class (`View.requestUnbufferedDispatch(InputDevice.SOURCE_CLASS_JOYSTICK)`, API 30), so each axis event reaches the host as it arrives.
- **Found on:** [Mario Kart World](../../games/0400C3F00006E000/README.md#found-on-this-game) with a Bluetooth Sony controller ("Wireless Controller") on the Honor PNM-N49: the log shows the input path working; the lag the player felt follows the long frames and the interval-2 frames.

### History reads fill every requested entry

- **Symptom:** buttons and menus work, the sticks do nothing in play (Super Mario Odyssey: its first hint, "Look Around", waited forever); an `nn::diag` abort with Result 0x2aca in the first frames of `nnMain` (Hollow Knight: Silksong, Unity 6000.0.50f1: `bt: sdk+0x514580 main+0x1296c64 …`).
- **Cause:** games read whole histories and ignore the returned count. Odyssey reads all 16 entries of `GetNpadStates`; the host filled only the newest. It polls every controller slot each frame, which moves the shared sampling number on by about 16, so the stick samples it combined were mostly empty, while buttons and the stick's direction bits (which menus use) still came through. Silksong's `main+0x1296c60` calls `hid::GetDebugPadStates(states, 16)` every frame, and the SDK's own reads a debug pad resource nothing initialized (module 202, hid); the host had only the single-state `GetDebugPadState`.
- **Fix:** the host now fills every requested `GetNpadStates` entry with the current state under consecutive sampling numbers; the `GetDebugPadStates` history form answers every requested entry as not connected, newest first with consecutive sampling numbers (`hle_hid.c`). `DM_KEYS` takes `RLeft` / `RUp` / `RRight` / `RDown` for the right stick.
- **Found on:** [Super Mario Odyssey](../../games/0100000000010000/README.md); [Hollow Knight: Silksong](../../games/010013C00E930000/README.md).
- **Note:** Odyssey's six-axis history is read the same way ([Six-axis sensors](#six-axis-sensors)).

### Scripted input frames counted twice on Android

- **Symptom:** (Android) `DM_KEYS` `f<frame>` steps and `DM_REC` recordings ran at 2.00 times the log's `[nvn] frame <n>` count, so a smoke route's `keys` and its `reach` row counted different frames, and a route written on a phone pressed at other moments on the Mac.
- **Cause:** an NVN game's present ticks the presented-frame count (`dm_guest_frame_tick`) in `nvn_present.c` `dump_frame`, beside the `[nvn] frame` count. On Android the same frame then reached the Vulkan replay's present thread (`vka_present.c`), which ticked it again for every shown frame. `DM_DETCLOCK`, which steps on the same tick, advanced twice a frame there too.
- **Fix:** only the game's present ticks; the present thread still runs the companion's per-frame tick. The count equals the `[nvn] frame` count on the Mac and on a phone, and a guest Vulkan game (`vka_guest.c`) counts its own presents as before. `packer/tests/test_guest_frame_count.py` checks that each present path ticks once. `DM_DETCLOCK` now advances once per game present on a phone too, so a step shorter than the game's own frame period (for example 16666667 on a 30 fps game) can stop the game at its first frames, as on the Mac (the note in `games/0100F2C0115B6000/README.md`): the step must be at least the game's frame period.
- **Found on:** [Horizon Chase 2](https://github.com/igawa6/peanuts-native/pull/1567) while writing its smoke route (Retroid Pocket Nova, Turnip 27.0.0-R2: 1.999 to 2.000 at 60 and 120 Hz); [issue #2462](https://github.com/igawa6/peanuts-native/issues/2462).

### Npad style set update event

- **Symptom:** the game never reads the controller (the title's "Press L+R" never sees a press; no `GetNpadState` call at all).
- **Cause:** it waits for the event bound by `hid::BindNpadStyleSetUpdateEvent` before reading.
- **Fix:** the host now signals it once when it is bound for a connected controller, and again when a player's controller connects or goes away.
- **Found on:** [The Legend of Zelda: Link's Awakening](../../games/01006BB00C6F0000/README.md) (SDK 8.2.0).

### Six-axis sensors

- **Symptom:** motion moves never happen; shaking does nothing (Super Mario Odyssey: cap throws by shaking).
- **Cause:** the host handed out six-axis handles but reported no sensor.
- **Fix:** it now reports one per connected controller: two for handheld or dual Joy-Cons, one otherwise, with the style, npad id and device in the handle. At rest the sensor lies flat: acceleration (0, 0, −1) G, no rotation, identity direction. Samples are 5 ms apart on the guest clock and numbered by time, so a history read returns the samples at those times. `DM_BTN_SHAKE` (`dm_input.h`: the iPhone shaken, Space on the Mac, `DM_KEYS` `Shake`) plays a side-to-side shake in whole cycles.
- **Found on:** [Super Mario Odyssey](../../games/0100000000010000/README.md): it reads all 16 history entries per sensor and ignores the count, like its npad history ([History reads fill every requested entry](#history-reads-fill-every-requested-entry)).
- **Note:** find a game's swing detector by probing the accelerometer value it reads (`DM_PROBE=main:626248@x8+10` in Odyssey 1.4.1).

### Live controller motion

- **Symptom:** motion controls do nothing with a controller that has a gyroscope (Breath of the Wild: aiming with its Motion Controls option on); the six-axis sensor always lies flat.
- **Cause:** the host's six-axis sensor had no source of motion: flat at rest, apart from the `DM_BTN_SHAKE` shake ([Six-axis sensors](#six-axis-sensors)).
- **Fix:** a controller with a gyroscope drives its player's sensor on the Mac and iOS (`GCMotion`, `motion_apple.h` → `dm_motion_set`, `hle_hid.c`); on iOS the phone's own device motion drives player 1's while no controller supplies fresh motion (`DmGamepad.m`). The orientation is integrated from the gyro with tilt correction toward the measured gravity (`motion_fusion.h`), in `SixAxisSensorState`'s units (G, revolutions/s, revolutions). After 300 ms without a sample the source expires; without another source the sensor lies flat again. A shake still adds on top. The switches are in [development.md, How it works](../development/development.md#how-it-works) (Input).
- **Source routing (resolved, review of PR #351):** sharing one integrator let phone and controller callbacks mix orientations, including with `DM_PHONE_MOTION=1`; checking only `hasRotationRate` also let zero-only controller reports suppress the phone. Each source now has its own orientation and timestamp: auto prefers fresh controller data, forced mode selects only the phone, and the Apple adapter waits for actual data before publishing. One-player games merge motion from the same controller slots as buttons. Motion settings initialize once with `pthread_once`; per-source locks also protect diagnostic timestamps. `t_hid` covers routing, expiry and concurrent startup under ThreadSanitizer; `t_motion_apple` covers activation, zero-only reports and detachment.
- **Upright initialization (resolved, review of PR #351):** the heading reference was parallel to gravity when the phone started upright, so projection produced a zero vector and silently left the orientation flat. A nonparallel reference now primes the orientation on the first sample; `t_motion` covers all six axis-aligned starting poses.
- **Back from the background (iOS):** iOS turns a manual-activation controller's sensors (DualSense, DualShock 4) off while the app is in the background and leaves them off, so the gyro stayed dead until the controller reconnected (reported by MacNativeGames on the iPad). Becoming active again sets `sensorsActive` once more for every attached controller (`dm_motion_rearm`, `front_ios.m`); not tested on a device here.
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) (1.9.0): motion aiming on a Mac with a DualSense. The iOS paths have not been tested on a device.
- **Note:** history entries repeat the newest sample; yaw drifts as on the console, with no recenter. The console's own sensor still reports no states ([SDK 20 six-axis sensor and amiibo (`nfp`) calls](#sdk-20-six-axis-sensor-and-amiibo-nfp-calls)), so motion follows the controller in docked mode.
- **Open:** [PR #286](https://github.com/seedds/nxnative/pull/286) has iPad aiming measurements and calibration controls to compare on a device before choosing shared defaults. Related reports: [#153](https://github.com/seedds/nxnative/issues/153), [#389](https://github.com/seedds/nxnative/issues/389).

### Android: the phone's sensors never started

- **Symptom:** gyro aiming does nothing on Android (Splatoon Raiders); the log has no `input: phone sensors on` line and no `[RED] input: no accelerometer` either.
- **Cause:** `GameActivity.onResume` starts the sensors (`Native.motionStart`) only when the game has started, but `start()` can run after the first `onResume` (the readiness check holds it, `readinessHold`), so the one call that starts them was skipped and nothing started them later.
- **Fix:** `onResume` records that the screen is resumed before it checks the start, and `hostSetup()` (run by `start()` and `attach()`) starts the sensors when it is, unless the game is paused. `nxhost_motion_start` does nothing when they already run.
- **Found on:** [Splatoon Raiders](../../games/0400380020056000/README.md) on Android, with the phone's own gyroscope. Check with `DM_MOTION_LOG=1` (the log shows the sample once a second).
- **Open:** a controller's own gyro (a DualSense or Switch Pro on the phone) still has no source on Android; only the phone's sensors reach the game.

### The phone's gyro aims badly: big movements, no steady hold

- **Symptom:** gyro aiming (Splatoon Raiders, issue 174) needs a large turn of the phone for a small move of the aim, and a held phone cannot keep the aim on a point: the cursor creeps up and down.
- **Cause:** the phone's rates reached the game unchanged (1:1, as a console's, but a phone is heavy and held out in both hands), with no setting for the scale and no dead zone for the tremor and sensor noise that a held phone always has. The tilt correction also trusted the accelerometer whenever |acc| was within 0.2 G of 1 G, so the hand's own acceleration while aiming read as tilt and pulled the pitch. Open: the 1:1 scale itself is unmeasured on a phone (`DM_MOTION_LOG=1`, a 90 degree turn in a second should read 0.25 rev/s).
- **Fix:** `motion_shape` (`motion_fusion.h`) applies a dead zone (0.5 degrees / s for the phone's gyro) and a sensitivity factor for the phone's gyro (`DM_MOTION_SENS`; Game settings › Controls › **Motion sensitivity** and the in-game panel's slider, which applies at once through `Native.motionSens` / `dm_motion_sens`: 10 to 150 %, default 50 %, the phone's gyro only: a controller's gyro keeps its real turn) to every source's rate before the orientation is integrated. The tilt correction's weight falls linearly from 1 at 1 G to 0 at 0.9 and 1.1 G.
- **Found on:** [Splatoon Raiders](../../games/0400380020056000/README.md). Phone check open.

### Android: a phone's own input device took player 1

- **Symptom:** on Xiaomi and POCO phones a connected controller (a GameSir X3 Pro) does nothing in a game that reads only player 1; the log has `input: device 3 (uinput-xiaomi) is player 1` and the controller as player 2, and `hid controller applet: 1 to 1 players wanted, 2 connected`. The on-screen controls hide even with no controller connected.
- **Cause:** the launcher gave every device that is not `InputDevice.isVirtual()` and reports a gamepad or joystick source a player when it connected, in the order of the device ids (`GameActivity.onInputDeviceAdded`), and the host gives the first device to connect player 1 (`pad_slots.h`). "uinput-xiaomi", a system device the phone makes with uinput, passes that filter and has a lower id than any controller connected later.
- **Fix:** `PadOrder.java` ranks devices by what Android reports, never by name: the device chosen as player 1, then external devices (`InputDevice.isExternal`) with gamepad buttons and an X / Y stick, other external gamepads, built-in ones with gamepad buttons, a stick and a vendor ID, then the rest. External devices get a player when they connect, best rank first; built-in ones only from their first input (a gamepad button, or an axis past half), so a device that never sends any takes no player and does not hide the on-screen controls. A device that gets a player takes player 1 when player 1 is free or held by a worse-ranked device, through the host's `nxhost_input_device_first` (`pad_slot_first`: the two trade players). The in-game panel's **Controllers › Player 1** picks a device by hand (kept by its descriptor for every game) or **Automatic**.
- **Found on:** [The Legend of Zelda: Ocarina of Time](../../games/0400486024DEC000/README.md) on a POCO F7 Ultra with a GameSir X3 Pro (Forgejo issues #42, #62). Not yet checked on a phone with a Xiaomi uinput device.

### A second controller on a player the game does not read

- **Symptom:** in a two-player game a second controller does nothing, and every co-op start fails: the log has `input: device 13 (Xbox Wireless Controller) is player 3`, `hid: player 3's controller is not used: the game supports no npad 2`, then `hid controller applet: 2 to 2 players wanted, 1 connected: too few, closed as the player would (canceled)` at each try.
- **Cause:** a Bluetooth controller paired during play came back as a new Android device (13) while its first device (12, player 2) was still listed. The new device took the next free player, 3, and when device 12 went away nothing moved it to the freed player 2. `pad_slots.h` keeps a freed player for the controller that left (so a controller that reconnects gets its player back), and the game reads only the npads it supports (`SetSupportedNpadIdType` {No1, No2}). On a Switch the controller applet assigns the connected controllers to the players the game asks for; the host's applet only counted them.
- **Fix:** controllers on players the game does not read (`dm_pad_usable`: their npad is not supported) take the free players it reads in the order they press a button, as a Switch's controller applet hands out the players. `pad_slots.h` keeps each controller's last press (`pad_slot_press`), and `pad_slot_fill` moves one controller to the lowest free player the game reads, with its name: the one given, or the one that pressed last (the lowest slot when none pressed). The Android front end (`input_android.c`) moves a controller on its own press, which then reaches the game on its new player. `hle_hid.c` calls the front end back (`dm_pad_usable_callback`) when the supported npads change, and when the controller applet opens on a front end without a join screen, before the applet counts; then the controllers that pressed last move first. A disconnect moves no one: the freed player stays kept for its controller until another one presses, with one exception: when a device with the same name connected less than 3 s before and sits on a higher player, it is the same controller listed again, and it takes the freed player at once (`pad_slot_back`; Android's descriptor does not tell them apart, since a controller without a unique id gets a new descriptor while the old device is listed). In a one-player game nothing moves (every controller already feeds player 1). The launcher looks at the players once a second (`GameActivity.padPlayers`) and makes the rumble routes again when one moved (`Rumble.reroute`). The Mac and iOS front ends do not register the callback or record presses yet.
- **Resolved** on Android by [The controller applet as a join screen](#the-controller-applet-as-a-join-screen): there the applet itself assigns the players, as on a console.
- **Found on:** [Orbitals](../../games/040032B023CA4000/README.md) on an AYN Thor (the built-in Odin Controller and an Xbox Wireless Controller over Bluetooth); the controller listed again also on [Super Mario Bros. Wonder - Nintendo Switch 2 Edition](../../games/040015100B514001/README.md) (device 18 on player 2, device 19 on player 3: Wonder reads players 1 to 4, and asked for three players).

### The game swaps or disconnects controllers

- **Symptom:** after a second controller presses L + R at Super Mario Bros. Wonder's title, that controller does nothing, and only player 1's controller (or, on the next screen, neither) drives the game.
- **Cause:** the game makes whichever controller presses at its title player 1 with `nn::hid::SwapNpadAssignment`, and it can let a controller go with `DisconnectNpad`. The host ignored both: the game took the Xbox controller for player 1 while the host still fed player 1's npad from the built-in controller.
- **Fix:** `hle_hid.c` hands both to the front end (`dm_pad_assign_callback`, with players: player 1 on the connected npad, Handheld in handheld mode, else No1) and signals the npads' style events. On Android (`input_android.c` `on_assign`) a swap trades the two players' controllers with their state (`pad_slot_swap`: names, presses, labels, motion calibration); a disconnect lets the controller go: it has no player until its next button press (not a stick), which connects it again with its name and labels (`g_known`). `StartLrAssignmentMode` / `StopLrAssignmentMode` (Joy-Con pairing) only log, as the host has no Joy-Con. The Mac and iOS front ends do not register the callback yet.
- **Found on:** [Super Mario Bros. Wonder - Nintendo Switch 2 Edition](../../games/040015100B514001/README.md) on an AYN Thor (the built-in Odin Controller and an Xbox Wireless Controller): with the swap the Xbox controller drives the game after its L + R at the title.

<!-- the console's own controls stay connected (#872) -->
### The built-in controller's stick stops after the game disconnects its npads

- **Symptom:** on a handheld with a built-in controller, The Legend of Zelda: Echoes of Wisdom stops reacting to the left stick on its load and file screens: the Yes / No confirmation cannot leave "No", while A, B and the D-pad still work. The in-game panel shows "Player 1: None". The log has hundreds of `hid: the game disconnects npad 0x20 (player 1)` lines and `input: the game disconnects player 1: device <n> (<controller>) has no player until it presses a button`.
- **Cause:** the game calls `nn::hid::DisconnectNpad` on every npad again and again on those screens, the Handheld npad (0x20) included. [The game swaps or disconnects controllers](#the-game-swaps-or-disconnects-controllers) let any disconnected controller go until its next button press, and a stick does not reconnect it, so the built-in controller's stick never reached the game. A console does not disconnect its own controls: its Disconnect Controllers setting leaves the attached Joy-Con connected, and the game plays in handheld mode there.
- **Fix:** general: `hle_hid.c` `DisconnectNpad` leaves the Handheld npad connected (one log line the first time); every other npad's controller is let go as before, and comes back on a press. Test: `t_hid` `t_assign` (Handheld again and again, No2 in handheld mode, No1 docked). Not run on a phone.
- **Found on:** [The Legend of Zelda: Echoes of Wisdom](../../games/01008CF01BAAC000/README.md#found-on-this-game) (issue #872, a Retroid Pocket Duo's built-in controller, 1.1.0); applies to every game that disconnects the Handheld npad.

### The controller applet as a join screen

- **Symptom:** a game's controller screen (`nn::hid::ShowControllerSupport`, the "press L + R" screen before local multiplayer) never shows: the host answered at once with the controllers already connected, so the players could not choose who plays, a controller on a player the game does not read stayed unused, and with too few connected the game got a cancel at every try (`hid controller applet: 2 to 2 players wanted, 1 connected: too few, closed as the player would (canceled)`).
- **Cause:** the host had no screen to show and nothing to wait for. On a console the applet stays open while the controllers join by L + R, in the order they press, and returns the players it assigned.
- **Fix:** on Android the applet is a join screen, every time the game opens it. `hle_hid.c` parses the game's `ControllerSupportArg` (`pad_join.h`: 0x430 bytes, read from the SDK's `SetDefault`, `SetExplainText` and `ShowControllerSupportCore` in Orbitals' SDK 21.4.2: min and max players, take over, left justify, single mode, a colour and a text per player) and hands it to the front end (`front_controller_support`), and the game's thread waits. `input_android.c` keeps the slots as they are while it shows and sends the pad keys to the join rules (`pad_join_key`), as the game's buttons (Button mapping, labels) and never to the game: the players are numbered in the order the controllers press L and R together, the first being player 1; with take over the controllers already on players the game reads start on them provisionally (left justify numbers them from player 1 without gaps), so A keeps them as they are, and the first L + R clears them and starts the numbering again from that controller. A on a joined controller ends it once at least the minimum (and one) joined; B cancels it only from player 1's controller (on a console the other players cannot); a controller that disconnects leaves its player. With no controller on player 1 the on-screen controls are its controller (the console's handheld one) and join by a button on the screen. On OK the joined controllers are the players (`join_apply`, with their labels and motion calibration); the others are not connected until they press a button, which connects them again as before (`g_known`). The launcher draws the screen (`CtrlScreen.java` with `dev.peanuts.controllers.JoinScreen`, the Players window: a card per player with the joined controller's picture and name, the game's colour and text, Cancel, Continue and the on-screen controls' Play with touch for touch) as an overlay that never takes the keys' focus, and reads the host's state (`nxhost_ctrl_state`) every 100 ms; Back cancels, and so does the game's screen closing for good. The game gets `{count, player 1's npad}` and OK, or 2202-3101. Without a front end that has a join screen (the Mac, iOS, the test) the applet answers at once as before.
- **Found on:** [Orbitals](../../games/040032B023CA4000/README.md) (Play Local asks for two players) on an AYN Thor.

### Players at a TV and in the hands

- **Symptom:** (Android) on a handheld at a TV or monitor its own controls stay player 1, so a Bluetooth controller is player 2 and a game for one player ignores it; in the join screen in the hands, a friend's controller pressing L + R takes player 1 from the person holding the handheld, who has to press L + R again to be player 2. On a phone whose controller hid the on-screen controls, the phone could not be player 1 by touch beside a friend's controller.
- **Cause:** the AYN Thor's own controls (Odin Controller, vendor 0x2020) say they are external, so `PadOrder` ranked them as a controller and gave player 1 to the device with the lower id. AYN's key mapping service (com.odin.mapping) also takes every controller that connects, hides it and sends its input on through a device of its own with AYN's vendor and product ID (2020:0111) and the controller's name, so a rule on the vendor alone would take a friend's Xbox controller for the Thor's own controls. The join screen followed the console's rule (the first L + R clears the taken-over players) and knew nothing of who was holding what.
- **Fix:** `PadOrder` knows the handheld's own controls (`own`: built in with buttons, a stick and a vendor ID, or AYN's own by its name, `PadKind.aynOwn`; a controller AYN's service sent on is a controller, and its picture comes from its name) and where the game is (`tv`: the game on a TV or monitor, or one connected, `Screens`; followed live through `RotationWatch`). In the hands they rank first (player 1, a friend's controller the next player; a built-in pad that gets its player by a press takes player 1). At a TV the controllers rank first, AYN's own controls get a player only from a press (at the start with no controller connected they play, there is nothing else), and on docking with a controller connected, or when the first controller connects, the handheld's own controls let their player go (`Host.release`; not when they were pressed in the last 30 s), so two controllers are players 1 and 2. The console mode is not used for this: Docked is the default of most games held in the hands. The join screen (`pad_join_keep`): a taken-over player 1 pressed in the last 30 s before it opened, or the on-screen controls on player 1, stays player 1 at another controller's first L + R, which joins after it (not for one player). The on-screen controls are taken over only while shown, and on a device without its own controls the screen's Play with touch takes player 1 also over a taken-over controller (`pad_join_first`); after an OK with them on player 1 they stay shown beside the controllers (`TouchControls.setTouchPlays`). A held key's repeats do not reach the screen, and A on a controller without L and R joins it. A game in handheld mode that asks again within 5 s of an OK with two or more players gets Switch to Docked on the screen. Tests: `t_hid` (`t_join`), `PadOrderJvmTest`, `ControllersJvmTest`.
- **Found on:** an AYN Thor (Android 13) with its Odin Controller and Bluetooth controllers (GitHub issue #337).

<!-- three Android input entries -->
### The phone's sensors were read five times a second

- **Symptom:** (Android) aiming by the phone's gyroscope trails the hand and moves in steps while the sticks turn the camera smoothly, in every game and most plainly in The Legend of Zelda: Breath of the Wild; logcat has `Looper: Invalid attempt to set NULL callback but not allowed for this looper` from the game's process when the sensors start.
- **Cause:** `motion_thread` (`input_android.c`) prepared its looper with `ALooper_prepare(0)` and gave the sensor event queue to it without a callback. A looper prepared without `ALOOPER_PREPARE_ALLOW_NON_CALLBACKS` refuses that, `ASensorManager_createEventQueue` does not report it, and the queue never woke `ALooper_pollOnce(200)`: the thread read the sensors when the 200 ms timeout ran out. Measured on an AYN Thor: the sensor service had each sample within about 17 ms of its timestamp, the host's thread up to 202 to 205 ms after it, in every 10 s window.
- **Fix:** the looper is prepared with `ALOOPER_PREPARE_ALLOW_NON_CALLBACKS`. A sample also carries the time it was measured (the event's `CLOCK_BOOTTIME` timestamp on the host clock, `dm_motion_set_switch_at`), the sensors are asked for 200 Hz, and every 10 s the thread logs `input: phone gyroscope: N samples a second, the longest gap, a sample arrives X ms after it was measured on average, Y ms at most`.
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) on an AYN Thor.

### The six-axis history repeated the newest sample

- **Symptom:** (Android) motion aiming feels late and loses part of a quick turn, most in a 30 fps game (The Legend of Zelda: Breath of the Wild), with the phone's own gyroscope; the present path is not behind (`DM_VK_PRESENT_TRACE=1`: a frame is on the screen about 11 ms after it is queued).
- **Cause:** `six_states` filled every entry of the history a game asks for with the newest sample. A game that reads the states since its last frame (`GetSixAxisSensorStates` once a frame) got one sample a frame: at 30 fps and a 109 Hz gyroscope, one of the three or four that arrived, and the turn the others measured never reached the game's rates.
- **Fix:** each motion source keeps its last 64 samples with their times (`live_motion.hist`), and entry i of a read is the sample that was current i x 5 ms ago (`motion_live_hist`: the source chosen as `motion_live` chooses it; a time before the oldest kept sample gives that one). One state read is the newest sample, as before. The first read logs `hid: the game reads N six-axis states at a time`. `t_peanuts_padgate` covers the history.
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) on an AYN Thor. Not yet confirmed by play.

### The join screen opened with nothing to choose

- **Symptom:** (Android) the controller join screen comes up in a single-player game about a second after every change of Console mode in the in-game panel, and has to be closed with A each time; the log has `oe operation mode 1 → 0`, then `controller applet: the join screen opens for 1 to 1 players, 1 already joined`.
- **Cause:** the mode change moves player 1's controller between the No1 and the Handheld npad (`dm_hid_opmode_changed`), the game sees its controller go and calls `nn::hid::ShowControllerSupport` for one player. Since [The controller applet as a join screen](#the-controller-applet-as-a-join-screen) every call opens the screen, also when one player is wanted and one controller is there.
- **Fix:** `hle_hid.c` `ctrl_support` answers at once, without the front end, in two cases: one player wanted and no device besides player 1's holds a player (the answer is player 1); and the first applet within 5 s of an operation mode change when the connected players are at least the minimum (the players as they are, capped at the maximum). A second connected controller outside that window, or a game that asks for more players than are connected, opens the join screen as before. `t_peanuts_padgate` covers both.
- **Found on:** [The Legend of Zelda: Link's Awakening](../../games/01006BB00C6F0000/README.md) on an AYN Thor.

<!-- a controller AYN's mapping service sends on -->
### A controller sent on by AYN's mapping service had two set-ups

- **Symptom:** (Android) on the AYN Thor a Switch Pro Controller set up on the Controllers page (Settings › Controls › Controllers) while it was the first controller connected was not set up when it came as the second, and the other way round. Connected first, before any set-up, its A lit the drawing's bottom button and B the right one.
- **Cause:** AYN's key mapping service (com.odin.mapping) takes the first external controller that connects, hides it and sends its input on through a device of its own with AYN's vendor and product ID (2020:0111, USB) and the controller's name; a controller connected after it comes as it is. A set-up was kept per vendor, product and name, so one controller had two. The service sends by letter (a Pro's A as `BTN_SOUTH`, which `Vendor_2020_Product_0111.kl` makes `BUTTON_A`), as the Pro's own key layout does (`BTN_EAST`, `Vendor_057e_Product_2009.kl`, also `BUTTON_A`), but the drawing took Android's names as positions (`BUTTON_A` the bottom button) for a controller under AYN's IDs.
- **Fix:** A set-up is kept per vendor, product and name (`PadSetup.key`, so a genuine Pro and a clone of the same name do not share one); under AYN's IDs it is kept by the name alone (`PadSetup.sentKey`), and `PadPrefs` keeps a copy there of the set-up the controller has when it comes directly and takes the re-sent copy's when that one changed last, so both ways in find the same set-up. `PadSetup.defaultParts` starts a Nintendo-style drawing (Pro, Joy-Con) under AYN's IDs with its letters in place, as for a Pro that comes directly. Tests: `ControllerPageJvmTest`.
- **Found on:** an AYN Thor (Android 13), a Switch Pro Controller registered through Android's uinput with its real name and IDs (`getevent`: A, B, X, Y arrive as `BTN_SOUTH`, `BTN_EAST`, `BTN_NORTH`, `BTN_WEST` connected first, as `BTN_EAST`, `BTN_SOUTH`, `BTN_NORTH`, `BTN_WEST` connected second). With a real Bluetooth controller: an Xbox Wireless Controller (045e:0b22, Bluetooth) comes as "Xbox Wireless Controller" under 2020:0111 (`dumpsys input`); only its keyboard and consumer-control devices keep 045e:0b22.

<!-- a controller AYN's mapping service sends on has no rumble -->
### A controller sent on by AYN's mapping service did not rumble

- **Symptom:** (Android) on the AYN Thor the first external controller connected (an Xbox Wireless Controller over Bluetooth) never rumbles, in games and on the Controllers page (Settings › Controls › Controllers): Rumble to find did nothing, and Rumble said "Not on this controller" for a controller that rumbles on other devices.
- **Cause:** AYN's key mapping service (com.odin.mapping) hides the first external controller and sends its input on through a device of its own (2020:0111, the controller's name; see the entry above). That device has no force feedback (`getevent -p`: no `FF` on it; on the Thor only `qcom-hv-haptics` has one), so Android gives it no vibrator and nothing reaches the controller's motors. A controller connected after it comes directly, with its own force feedback.
- **Fix:** none in Peanuts: the controller's own device is hidden by the service. The Controllers page says why: Rumble reads "Not while the AYN Thor's mapping service passes it on" and Rumble to find answers "No rumble: the AYN Thor's mapping service passes this controller on without it." (`ControllersActivity.sentOnByAyn`). Test: `tests/test_controllers_page.py`.
- **Found on:** an AYN Thor (Android 13) with an Xbox Wireless Controller (045e:0b22) over Bluetooth, the only external controller (`dumpsys input`, `getevent -p`).

### The phone's motion in the picture's frame

- **Symptom:** on iPhone Duo's inner display the phone's gyro is turned a quarter turn: tilting up and down moves the pointer left and right, and the other way round ([GitHub issue #569](https://github.com/seedds/nxnative/issues/569)); the outer display is right.
- **Cause:** Core Motion delivered the phone's samples in the hardware frame, and `DmGamepad.m` turned them into the Switch frame by the interface orientation (`motion_phone_to_switch`, `motion_fusion.h`). That holds only where the hardware frame is the screen's portrait frame, as on a phone with one display. The Duo's inner display is a quarter turn from it, and it ignores the app's supported orientations.
- **Fix:** on iOS 27 and later the pad view, full screen over the picture, is the motion manager's `deviceMotionBody`: Core Motion then delivers rotation rate, gravity and user acceleration in that view's frame, for whichever display shows it and however it is turned, which is the Switch frame as it is (x to the right of the picture, y to its top, z toward the player), and the orientation map is skipped. iOS 26 keeps the map. No device model or fold state is checked.
- **Found on:** [Super Mario Galaxy](../../games/010099C022B96000/README.md): the gyro pointer on the inner display, reported by klave7. Not yet tested on a device: on the Duo's inner and outer displays and on a phone with one display running iOS 27, `DM_MOTION_LOG=1` should read acc `0 0 -1` with the phone flat and still.
- **Open:** while the scene is not full screen (Split View on the inner display) Core Motion falls back to the hardware frame without a flag that says so, and the samples are still taken as the view's frame.

### Switch Pro Controller advertises motion but sends zeroes

- **Symptom:** a Pro Controller's buttons work on the Mac, but its gyro pointer never moves; `GCMotion` callbacks arrive with acceleration and rotation all zero.
- **Cause:** the macOS driver can expose empty motion through GameController while its underlying Nintendo HID `0x30` reports contain IMU data ([PR #296](https://github.com/seedds/nxnative/pull/296)). The OS driver lies outside this repository; the passive HID adapter is a workaround for that platform defect.
- **Fix:** `motion_pro_mac.h` listens nonexclusively to vendor `057E`, product `2009`, without sending commands or changing the driver's configuration. `motion_pro.h` converts the three signed little-endian samples to G and rad/s in the Switch frame; their nominal 5 ms spacing reaches the shared integrator through `dm_motion_set_hid`. Each HID device owns its buffer and decoder. HID, GameController and phone orientations stay separate; usable GameController data wins, otherwise fresh HID data supplies that player's controller motion. Removal, focus loss or ambiguous routing clears only the HID source; 300 ms of silence expires it. `DM_MOTION_HID=0` disables the reader; `DM_MOTION=0` disables all motion.
- **Routing limit:** GameController exposes no public per-controller HID identity. Raw motion is enabled only with one physical Pro and one GameController Pro, using that controller's existing player slot (including `DM_KBD_PLAYER=own` / `DM_PAD_MERGE`). Multiple Pros keep their GameController paths; raw data is never assigned to the first controller by guesswork. Synthetic GameController HID devices are excluded with Apple's `GCSyntheticDevice` property.
- **Open:** passive reading cannot obtain factory calibration without issuing SPI commands alongside the OS driver. Nominal scales are 4096 counts/G and 70 mdps/count ([protocol research](https://github.com/dekuNukem/Nintendo_Switch_Reverse_Engineering/blob/master/imu_sensor_notes.md)); no automatic bias learning removes slow intentional turns. Sample order follows that research and [Linux hid-nintendo](https://github.com/torvalds/linux/blob/master/drivers/hid/hid-nintendo.c); SDL reverses it. Confirm order, sensitivity, drift and reconnects on hardware before calling the reworked reader device-tested. `t_motion_pro`, `t_motion_pro_mac` and `t_hid` cover decoding, timestamps, ownership, removal, ambiguity and source fallback with synthetic inputs.
- **Found on:** [Super Mario Galaxy](../../games/010099C022B96000/README.md), docked pointer on a Pro Controller.

### SDK 20 six-axis sensor and amiibo (`nfp`) calls

- **Symptom:** SDK 20 calls that reach a service; `nfp`'s `AttachActivateEvent` / `AttachDeactivateEvent` crashed in the SDK at `sdk+0x3f2a78`.
- **Fix:** the console six-axis sensor (`hid::*SevenSixAxisSensor*`) reports zero states; more `nfp` calls are hooked: `AttachActivateEvent` / `AttachDeactivateEvent`, the two-argument `Mount`, `Unmount`, `GetCommonInfo`, `GetRegisterInfo`, `GetState`, `Finalize`. The host answers as a console with no amiibo.
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) (1.9.0, SDK 20.5.22). [Super Mario Bros. Wonder](../../games/010015100B514000/README.md) 1.2.1 already initialized `nn::nfp` at boot ([A game update imports SDK calls the base game did not](#a-game-update-imports-sdk-calls-the-base-game-did-not)).

### NFC initialization beside the amiibo library

- **Symptom:** selecting amiibo initializes `nfp`, then the game connects to the unserved `nfc:user` service and aborts in `nn::nfc::Initialize`.
- **Cause:** a game can call the general NFC library (`nn::nfc`) itself, beside the amiibo library (`nn::nfp`). The host takes over the whole `nfp` family, but `nfc::Initialize` stayed in the SDK and connected to `nfc:user`.
- **Fix:** `hle_sdk16.c` takes over `nn::nfc::Initialize`, `Finalize`, `GetState` and `IsNfcEnabled`. Initialize and Finalize only track the library's state (no service session), and `IsNfcEnabled` answers false: a console with NFC switched off, so the game shows its own "NFC is disabled" message and returns to its menu. The `nfp` answers are unchanged. `engine/host/tests/t_nfc.c` checks the hooks. Of the games here, only Hyrule Warriors: Definitive Edition calls `nn::nfc` from its own code; the others have it only inside the `sdk` module.
- **Open:** `nfp` answers as a console with NFC on and no amiibo ([SDK 20 six-axis sensor and amiibo (`nfp`) calls](#sdk-20-six-axis-sensor-and-amiibo-nfp-calls)), so a game that asks both libraries gets two different consoles, and the game's message points to a System Settings switch the host does not have. Answering `IsNfcEnabled` true would match `nfp`, but the game's amiibo path after it has not been run.
- **Found on:** [Hyrule Warriors: Definitive Edition](../../games/0100AE00096EA000/README.md) 1.0.1 (SDK 3.5.1), entering amiibo from the title screen (GitHub issue #708). With the fix, the message opens, closes and opens again.

### The amiibo library's state before Initialize

- **Symptom:** leaving a shop aborts the game every time: `game called nn::diag abort: Result 0, call site sdk+0x145198` with `[diag] abort at :  (:0) message format ` (all empty) and no `nfp::Initialize` line anywhere in the log. The call site is `nn::diag::detail::AbortImpl`; the frame after it is `nn::os::DestroySystemEvent` (`sdk+0x346ed8` in `sdk` build `2d369d99…`).
- **Cause:** `nn::os::DestroySystemEvent` aborts unless the event's state is 1 (an event) or 2 (an inter-process event), so the game destroyed events it never made. `nn::nfp::GetState` answered 1 (initialized) at all times, while the SDK's own answers 0 (None) when no client interface exists, before `Initialize` and after `Finalize` (`sdk+0x31c050`). A game that never initialized `nfp` heard that the amiibo library was up and took its amiibo events down.
- **Fix:** `hle_sdk16.c` keeps the library's state: `Initialize` sets 1, `Finalize` sets 0, and `GetState` answers it. With amiibo on, `engine/peanuts/peanuts_amiibo.c` already answered this way. `engine/host/tests/t_nfc.c` checks the state before `Initialize`, after it, after `Finalize` and through a second cycle.
- **Found on:** [Monster Hunter Rise](../../games/0100B04011742000/README.md) 16.0.2 (SDK 11.4.3), leaving a merchant (the merchant's menu is where the game reads amiibo); GitHub issues #2604, #2628, #2643.

### An imported amiibo comes without the game data saved on the figure

- **Symptom:** with amiibo on, a figure imported from a `.bin` behaves as a new one: Wolf Link comes with 3 hearts though the figure has 20 saved. The log has `amiibo: <ID>-<UID> placed (the game was searching)` and no `amiibo: area <access ID> written` after it; from the fix on, `amiibo: no area <access ID> on it`.
- **Cause:** the import (`AmiiboBin`) read only a dump's ID (0x54) and UID. The game data on a figure (its application area) is encrypted in a dump as a reader takes it from the figure, and Peanuts reads no keys, so the stand (`engine/peanuts/peanuts_amiibo.c`) kept no area for the game's access ID and `OpenApplicationArea` answered "no area" (nfp 128). A decrypted dump, which holds the area in the clear, was refused as "no amiibo".
- **Fix:** `AmiiboBin` knows a decrypted dump by the tag's fixed bytes at 4 and 0x28 and reads its UID (0x1D4), ID (0x1DC) and area (access ID at 0xB6, 0xD8 bytes at 0xDC, when bit 5 of 0x2C says there is one); the import keeps it as `area-<access ID>.bin`, which the stand hands to a game that opens that access ID. An encrypted dump still gives only ID and UID, and the import's line and the amiibo's page say its game data stays behind. No keys are read; nothing is written back to the file ([peanuts-docs/players/AMIIBO.md](../players/AMIIBO.md)). Tests: `AmiiboJvmTest` (`tests/test_amiibo.py`).
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) 1.6.0, a Wolf Link figure with hearts from Twilight Princess HD, on 0.1.11 (issue #2014, Poco F6). Applies to every game that reads data a figure carries.

### Vibration values flushed by the SDK's vibration graph

- **Symptom:** abort in `nn::sm::Initialize` under `nn::hid::VibrationNode::Update`.
- **Cause:** the SDK's vibration graph flushes queued values with `hid::detail::SendVibrationValues`, which opens the hid service. The game sets handles on its `VibrationTarget`s even when the host reports no vibration device.
- **Fix:** the flush calls it through the PLT, so an `HLE_FORCE` on that symbol catches it and returns success (`hle_hid.c`).
- **Found on:** [Metroid Dread](../../games/010093801237C000/README.md).

### Whether a vibration device is mounted

- **Symptom:** with rumble on, `[RED] sf: the game connects to service hid itself`, then `CRASH sig=11 addr=0` in `hid::detail::IsVibrationDeviceMounted` (`sdk+0x24254c` in SDK 7), under `hid::IsVibrationDeviceMounted`. With rumble off in the host's settings the game never asks.
- **Cause:** the SDK's own call opens the hid service, which sm refuses (0xe15), and reads the null service object. Games ask only for handles `GetVibrationDeviceHandles` returned, which it returns none of with rumble off.
- **Fix:** `hle_hid.c` answers it. On Horizon a device is mounted when the npad's connected controller has the handle's style and an actuator on that side; the host reports it mounted when the channel has an output, as `GetVibrationDeviceInfo` reports the device.
- **Found on:** [Super Mario Odyssey](../../games/0100000000010000/README.md) 1.4.1, entering a Sand Kingdom pipe (`main+0x5d3150` asks for each handle of a controller whether any is mounted; GitHub issue #715). No other local game imports it.

### Whether an Ounce vibration device is mounted

- **Symptom:** with rumble on, `[RED] sf: the game connects to service hid itself, which the host does not serve`, then an abort with Result 0xe15 at `sdk+0x6c8e54` under `nn::hid::detail::IsOunceVibrationDeviceMounted` / `nn::hid::IsOunceVibrationDeviceMounted`. In Ocarina of Time, the game aborts as soon as a button is pressed to play the ocarina (e.g. learning Zelda's Lullaby). With rumble off the game never asks.
- **Cause:** in SDK 22 (Switch 2 / Ounce), `nn::hid::IsOunceVibrationDeviceMounted` replaces `IsVibrationDeviceMounted`. Its internal helper in the SDK attempts to open the `hid` service via `sm` (`CreateHidServerProxy`), which `sm` refuses (0xe15) because the host provides `hid` via HLE. The SDK checks the result and aborts. When rumble is off, `GetVibrationDeviceHandles` returns 0 handles, so the game's check skips calling `IsOunceVibrationDeviceMounted`.
- **Fix:** `hle_hid.c` takes over `_ZN2nn3hid29IsOunceVibrationDeviceMountedERKNS0_21VibrationDeviceHandleE` with `HLE_FORCE`. Like `IsVibrationDeviceMounted`, on Horizon a device is mounted when the npad's connected controller has the handle's style and an actuator on that side; the host reports it mounted when the channel has an output (`vib_targets`).
- **Found on:** [The Legend of Zelda: Ocarina of Time](../../games/0400486024DEC000/README.md) (update v131072, SDK 22.2.8), playing an ocarina note after learning Zelda's Lullaby on Android (Snapdragon 8 Elite, Turnip V39; report and player log).

### Vibration handles before a controller is reported

- **Symptom:** `DM_RUMBLE_LOG=1` shows the game's startup handle request answered with none, then every vibration value sent to handle 0 and reaching no output for the whole session, although a controller with haptics (a DualSense on the Mac) is connected. A game that rumbles would stay silent.
- **Cause:** `hid::GetVibrationDeviceHandles` answered 0 handles until a controller's haptics were routed. Games ask once at startup, before GameController reports the pad, and keep the answer. On Horizon the handles are computed from the npad id and style alone (libnx `_hidGetVibrationDeviceHandles`).
- **Fix (resolved):** the handles no longer wait for a routed output: with rumble on and an output sink installed (`dm_haptics_enabled`), a connected npad style gets its two handles; `vib_send` checks for an output at each send (`hle_hid.c`). No sink, rumble off or a disconnected npad still get none, and `IsVibrationPermitted` still follows the routed outputs. `DM_RUMBLE_LOG=1` logs the handle requests and, once a second, the values sent, those with no routed output and the peak amplitude. Each input value is counted separately, including mixed batches; a mutex protects the diagnostic totals across game threads. `t_hid` covers cached startup handles delivering a nonzero value after routing, mixed-batch diagnostics and concurrent sends; `t_hid_tsan` checks those sends for data races.
- **Found on:** [Unicorn Overlord](../../games/010069401ADB8000/README.md) (the Asian release, `010054B01AD92000`), in the log only: the game has no rumble of its own (it sends amplitude 0 throughout), so nothing could be felt before or after. Not yet checked on a game that rumbles.

### Controller haptic engines without advanced players

- **Symptom:** a controller (an Xbox Wireless Controller, a GameSir Super Nova, a GameSir Cyclone) never vibrates in a game on the Mac or the iPhone, though iOS Settings' Identify buzzes it; the log repeats `[RED] haptics: controller left handle create player: Couldn’t communicate with a helper application. (NSCocoaErrorDomain 4097)`. The engine itself starts.
- **Cause:** the engines that `GCDeviceHaptics` makes are served by `gamecontrollerd`, which tells CoreHaptics whether it offers advanced pattern players (`HapticServerConfig.supportsAdvancedPatternPlayers`; its log: `Server returned: supports audio: 0 adv players: 0`). `-[CHHapticEngine createAdvancedPlayerWithPattern:error:]` does not check that; the request reaches the server, which refuses it, and the XPC reply comes back as NSCocoaErrorDomain 4097, on every locality (All, Default, Handles, Left Handle, Right Handle). The output made only advanced players (a looping 30 s event driven by dynamic parameters), and a player failure is retried on the same handle, so the fallback to the default locality could not help either. On the Mac the refusal also leaves that engine unusable: a plain player or a restart on it fails with -4810. A plain `CHHapticPatternPlayer` on a new engine plays and takes dynamic intensity and sharpness controls.
- **Fix (resolved):** when the advanced player cannot be made, the channel drops that engine, makes a new one and keeps using plain players (`haptics_apple.m`, log line `has no advanced players … plain players`). A plain player cannot loop, and one stopped in the middle of an event left the Xbox controller's motors running at its level after the engine and the process were gone, until the controller was switched off. So plain players play pulses of 0.5 s that end on their own: the next one is scheduled where the last ends while the effect lasts, each starts at the current level (its pattern's initial control) and takes later levels as controls, and a stop sends level 0 to the playing pulses and stops the engine only after the last one has ended. Checked on an Xbox controller through the host's own `haptics_apple.m`: low and high levels are told apart, full level feels like a plain pattern at intensity 1, and the motors stop after the effect. `t_haptics_apple` covers a server without advanced players: the new engine, the pulses following each other, no pulse cut by a stop.
- **Left and right handle engines override each other (current).** Without advanced players, the engines of `LeftHandle` and `RightHandle` playing at once were not felt on the Xbox controller, while one engine on `Handles` (or on `All`) at the same intensity was; a trigger engine playing beside them likewise drowned them out. So a split route whose first advanced player is refused becomes one engine on `Handles` (`Default` when the controller does not list it) that plays both motors mixed (`merge`, log line `plays both motors on one engine`): the rumble is the same on both sides. `t_haptics_apple` covers the merge.
- **Low levels on rotating motors (open).** Controller motors and the Switch's resonant actuators disagree at low amplitudes, in two directions. The Xbox controller's motors showed nothing at intensity 0.05, a faint buzz from about 0.1 and a soft one at 0.3, so Breath of the Wild's charged attack (0.07 for about 3 s, `DM_RUMBLE_LOG=1`) was not felt even at `DM_RUMBLE_GAIN=2.5`. Mario Kart 8 Deluxe holds its low band at 0.1–0.4 all race long (about 30 changes a second, 0.84 peaks every few seconds): a texture on a Joy-Con, rumble that never lets up on a DualShock 4's motors. A floor with a square-root rise (0.15 + 0.85·√x) fixed the first and would make the second much worse, so the mapping stays linear. `DM_RUMBLE_MIN=0..0.9` (default 0) silences controller levels below it and stretches the rest over the full range, on every controller route; 0.45 leaves Mario Kart 8 Deluxe's crashes and drifts, as an emulator gives them on that controller. `t_haptics_apple` covers the cutoff.
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) (1.9.0), on macOS 27.0.1 with an Xbox Wireless Controller over Bluetooth and an Xbox 360 USB receiver; [NieR:Automata The End of YoRHa Edition](../../games/010056B015FE8000/README.md) (the Asian release, `0100B8E016F76000`) on an iPhone with a GameSir Super Nova in DualShock 4 mode, which plain players fixed; [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) (4.0.1) on macOS 27.0.1 with a GameSir Cyclone; the same error in issue #219 (Sifu, provisional profile), controller unnamed.

### DualShock 4 rumble through its effects report

- **Symptom:** on the Mac, a DualShock 4 or a controller that presents itself as one (a GameSir Cyclone over Bluetooth: HID vendor `054C`, product `05C4`, `productCategory` "DualShock 4") does not rumble; Core Haptics failed on every locality with NSCocoaErrorDomain 4097 (issue #363, also in a minimal Swift app), while the same controller rumbles in an SDL-based emulator.
- **Cause:** the Core Haptics route was the only one. SDL's hidapi driver does not use it for a DualShock 4: it writes the controller's effects report, which needs no haptics server and keeps the strong and weak motors apart, where a server without advanced players merges them (above).
- **Fix (resolved):** on the Mac, a controller GameController calls a DualShock 4 is driven through that report when an IOHIDManager match on vendor `054C`, product `05C4` / `09CC` / `0BA0` is there (`ds4_route`, log line `rumble through the DualShock 4 effects report`): report `0x11` over Bluetooth (78 bytes, flags `0xC4`, rumble-only flag `0x01` so the light bar is left alone, CRC32 over `0xA2` and the first 74 bytes), `0x05` over USB (32 bytes), sent only when a motor byte changes. As the emulators feed SDL, the strong motor follows the low band and the weak one the high band (0.85 / 0.15 left / right), linearly, with `DM_RUMBLE_GAIN` and `DM_RUMBLE_MIN`. Without the HID device the controller keeps the Core Haptics route. GameController does not name a controller's HID device, so two DualShock 4s each get one, possibly swapped. `t_haptics_apple` covers the CRC and the fallback without the device; no test drives the report itself. iOS is unchanged.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) (4.0.1) and [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) (1.9.0) with a GameSir Cyclone over Bluetooth on an M5 Pro, macOS 27.0.1: rumble on crashes and drifts (with `DM_RUMBLE_MIN=0.45`), on hits and chopping, stopping after each. Not checked: a genuine Sony DualShock 4, the USB report.

### Scripted presses on a path of their own

- **Symptom:** with a controller connected (a DualShock 4 here), `DM_KEYS` and `DM_CTL` presses are logged (`DM_KEYS: … press …`) but the game does not react to them, or only now and then; without the controller the same script works.
- **Cause:** scripted presses went through player 1's controller path (`dm_pad_set`). A connected controller publishes its whole state there on every change, replacing scripted holds and sticks; the press latch preserves only the first read. Script release also cleared the physical controller's state.
- **Fix (resolved):** `DM_KEYS` and `DM_CTL` set buttons, a press latch and sticks of their own (`script_set` in `hle_hid.c`), ORed with the keyboard / touch path and player 1's controller when the game reads player 1; for the sticks, the one deflected more wins. Shake includes the scripted path too.
- **Check:** `engine/host/tests/t_hid.c` (`t_script`) runs the scripted publisher with a controller update during the hold: buttons survive repeated reads after the latch is consumed, the scripted stick wins over drift, shake continues, and release preserves physical input. Short presses are latched once, all four axes reach the handheld npad, and player 2 stays separate.
- **Found on:** Batman: Arkham Knight (`0100ACD0163D0000`), reported in [PR #326](https://github.com/seedds/nxnative/pull/326) while driving the opening route with `DM_KEYS` and a DualShock 4. Reproduced independently in the host HID test without game files; its game profile is not in this checkout.

### Touch gestures recognized from the touch points

- **Symptom:** taps in handheld mode do nothing, though the game reads the touch screen (the title's PRESS ANY BUTTON, the menus' cards).
- **Cause:** the game's touch handler (`main+0x42f1ac`) uses `GetTouchScreenState` only to track the finger and takes its taps, pans and swipes from `hid::GetGestureStates` (it acts on types 5–9), which the host answered with no entries.
- **Fix:** the host now recognizes gestures from the same touch points, by yuzu's rules plus an 8 px slop before a touch counts as moving (`hle_touch.c` `gesture_sample`, unit test `t_gesture`; only in handheld mode, as touches): Touch, Press after 0.5 s, Pan, Pinch / Rotate with two fingers, Cancel on a change in the finger count, then Tap (IsDoubleTap within 0.35 s), Swipe above 400 px/s or Complete, and Idle. For every game.
- **Check:** every menu, the cards, the map's drag and flick worked by touch with it. `DM_TOUCH_LOG=1` logs each gesture entry, and a `DM_CTL` line `drag <x0> <y0> <x1> <y1> [seconds]` moves a finger for testing pans and swipes on the Mac.
- **Found on:** [Taiko Risshiden V DX](../../games/0100346017304000/README.md) (SDK 12.3.3, Koei Tecmo's KTGL).

### Touch screen states fill every entry asked for

<!-- touch history (hle_touch.c touch_history), first met on Brotato -->

<!-- touch_history, first met on Brotato -->

- **Symptom:** a black screen with sound right after the developer logos, for minutes, with the main thread busy, in handheld mode. `DM_STALL_DUMP` shows it inside one loop of the game's input code.
- **Cause:** `nn::hid::GetTouchScreenStates<N>(states, count)` filled entry 0 and returned 1. Brotato (Godot 3.6.1, `main+0x1ed38`) reads all 16 entries whatever count comes back, takes those whose sampling number is newer than the last it handled, and walks each one's touch count. Entries 1–15 held the game's own stale stack bytes, with touch counts in the hundreds of thousands.
- **Fix:** the host keeps its last 16 reads of the touch screen and fills every entry asked for (at most 16), newest first, as hid's ring does on a console once it has run for a moment (`hle_touch.c` `touch_history`, called from `hle_hid.c` `touch_states`). Entries older than the kept reads carry a lower sampling number and no touch point.
- **Check:** `t_touch_hist` (in `engine/host/tests`, 10 checks) covers the order, the old entries, the count returned and the bounds, with hand-written values; it fails on the old behaviour. Brotato reached its menus and played on the Odin 2 with it.
- **Found on:** Brotato (`01002EF01A316000`) 1.1.14.5a.

### Mac pointer stays over the game

- **Symptom:** on the Mac, the mouse pointer stays over the game picture while playing with a controller or the keyboard, in a window and in fullscreen ([issue #675](https://github.com/seedds/nxnative/issues/675)).
- **Cause:** AppKit hides the pointer only for an app that asks, and `front_mac.m` never asked.
- **Fix:** a key the game takes, a controller button or a stick past 15% (GameController and raw HID pads alike, `pad_set`) calls `[NSCursor setHiddenUntilMouseMoves:YES]` (`cursor_hide_for_input`), only while the game window is key, the app is active and the pointer is over the content view. AppKit shows the pointer again on the next mouse movement, and `input_release` shows it when the window loses focus. The mouse is the touch screen, so touching shows the pointer.
- **Check:** with the pointer over the game, a controller button or the keyboard hides it; moving the mouse shows it; over the title bar, or with another app active, it stays.
- **Found on:** every game on the Mac (general); [PR #584](https://github.com/seedds/nxnative/pull/584).

### Mac display sleep during controller play

- **Symptom:** the Mac dims or turns off its display and can reach the lock screen while the player is using a controller, in a window or in fullscreen.
- **Cause:** macOS counts keyboard and mouse input as user activity, not a controller's, so its display-idle timer keeps running. The host's `NSActivityUserInitiated | NSActivityLatencyCritical` activity (`front_run`) prevents idle system sleep, not display sleep.
- **Fix:** while the game window is key, `front_mac.m` holds a second activity with `NSActivityIdleDisplaySleepDisabled` (`display_awake`; `pmset -g assertions` shows `PreventUserIdleDisplaySleep` "NxNative active game window"). `input_release` lets go of it when the window loses focus or is minimized, `input_resume` takes it again, and startup takes it if the window became key before the focus observers were installed. Windowless runs never hold it. An explicit lock or sleep still works, and no input is synthesized.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) on the Mac, controller play; every game on the Mac (general); [PR #741](https://github.com/seedds/nxnative/pull/741).

### Mouse, keyboard and key code maps

- **Symptom:** the first boot aborted in `hid::GetMouseState` (the SDK's mouse resource was never initialized).
- **Fix:** hooked: `hid::GetMouseState`, `hid::GetKeyboardStates`, and `kpr::GetKeyCodeMap`, which asks the settings service (`settings::detail::GetKeyCodeMap`) for the keyboard layout's map; the host leaves the map zero.
- **Found on:** [13 Sentinels: Aegis Rim](../../games/01003FC01670C000/README.md) (SDK 11, `GetMouseState`); [Monster Hunter Rise](../../games/0100B04011742000/README.md) (SDK 11, `GetKeyboardStates`); [DRAGON QUEST VII Reimagined](../../games/0100A9D01C446000/README.md) (`kpr::GetKeyCodeMap`: the game zeroes a 0x1000-byte map and fetches it only once a keyboard reports keys, `main+0x1f0eb4`).

### Poké Ball Plus (Palma)

- **Symptom:** the first boot crashed in `hid::detail::SetPalmaBoostMode`, a null read at `sdk+0x238eb0` (the hid service never opened).
- **Fix:** the Poké Ball Plus calls (`hid::*Palma*`, 26 functions) answer that none is connected: no npad has the Palma style, so the game never gets a connection handle, and every call on a handle fails (`hle_hid.c`).
- **Found on:** [Pokémon Sword](../../games/0100ABF008968000/README.md) (SDK 7).

### IR camera reported unconnected

- **Symptom:** undefined `irsensor` imports found from the import list ([Listing a game's unhooked imports before they are met](#listing-a-games-unhooked-imports-before-they-are-met)).
- **Cause:** Bezel Engine's input layer makes one (an IR camera) per controller and asks its status (`main+0x497f84`).
- **Fix:** the IR camera (`irsensor`) answers every camera unconnected, and processors cannot run.
- **Found on:** [Big Brain Academy: Brain vs. Brain](../../games/0100620012D6E000/README.md) (SDK 11.4.3, NintendoWare Bezel Engine).

## Software keyboard and applets

### System applets opened by `Show…` calls

- **Symptom:** null read in `sdk` under `nn::applet::CreateLibraryApplet` (Engage: title menu → DLC → `nn::ec::ShowShopAddOnContentList`); `Show…` overloads found in the imports before they were met.
- **Cause:** every `Show…` call that opens a system applet (eShop, friend lists, web pages, error screens) goes through the applet proxy that `oe::Initialize` would have set up, and the host has none.
- **Fix:** hook each `Show…` overload the game imports: list `main`'s undefined symbols containing `Show` / `Applet` and grep the host sources for each mangled name; one overload missing is enough to crash. The shop calls return `void` and act as if the player closed the shop (`hle_misc.c`); the friends and general web ones return failure (`hle_friends.c`, `hle_offline.c`). `web::ShowOfflineHtmlPage` returns `RES_OK` and writes `OfflineExitReason::CallbackUrlReached` (4) to offset 0 of `OfflineHtmlPageReturnValue` so games that require offline EULA / privacy-policy confirmation at boot do not loop forever. `err::ShowNetworkServiceError` and `err::ShowApplicationError` are logged. Also hooked, found in the imports before they were met: the `ShowShopAddOnContentList(UserHandle)` overload, and the `ec::ShowShop…` overloads without an `ApplicationId` (they show the calling application's own pages). `ec::ShowShopSubscriptionDetails` is under [Shop service accessors](#shop-service-accessors).
- **Found on:** [Fire Emblem Engage](../../games/0100A6301214E000/README.md) (the shop calls); [Octopath Traveler 0](../../games/01005270232F2000/README.md) (`web::ShowOfflineHtmlPage`); BioShock Infinite: The Complete Edition (`0100D560102C8000`, SDK 9.3.1, offline EULA and privacy pages loop until `ShowOfflineHtmlPage` returns `RES_OK` with `CallbackUrlReached = 4`); [Pokémon Sword](../../games/0100ABF008968000/README.md) (SDK 7, `err::ShowNetworkServiceError`); [Pokémon Legends: Z-A](../../games/0100F43008C44000/README.md) (19.3.11: `ShowShopAddOnContentList(UserHandle)`, `err::ShowApplicationError`); [The Great Ace Attorney Chronicles](../../games/010036E00FB20000/README.md) (SDK 10.4.1: the overloads without an `ApplicationId`).

### A persistent offline page session (`web::OfflineWebSession`)

- **Symptom:** a null read in `sdk` (`sdk+0x140784`) right after the save mounts, under `nn::web::OfflineWebSession::Start`. Super Mario Sunshine in Super Mario 3D All-Stars (`010049900F546002`, SDK 9.5.1).
- **Cause:** the game starts a page session at boot for the collection's menu, an HTML page of the collection's launcher (StardustMenu) over the game, apart from the game's own pause menu, and the SDK's `Start` needs the applet service the host does not have. When that menu opens the game polls `TryReceiveContentMessage` until the page speaks, sends it `appear`, waits for it to close, and reads the last URL: `http://localhost/return_to_launcher` goes back to the launcher, any other resumes the game (its query the camera settings).
- **Fix:** `hle_offline.c` stands in for the whole session: `Start` hands back an event that never fires, the page answers at once, takes every message, and closes with `BackPressed` and no URL (`web::OfflineWebSession::Start (no page: the session stands in, the collection's menu closes at once)`). The collection's menu closes at once, so its camera settings and its return to the launcher are not there. The game's own pause menu does not use the session: Sunshine's (+) saves and returns to its title.

### Library applets take the application's focus

- **Symptom:** entering 2P stops the game on its 2P screen: the same frame repeats, the music plays, no controller does anything, until the window loses and regains focus (Mario Kart 8 Deluxe, every launch). With one controller, once that was fixed: the 2P character select ignores input while the log shows the controller applet opened again every few frames.
- **Cause:** on Horizon a library applet takes the application's focus. am sends message 15 with OutOfFocus when it opens and 15 with InFocus when it closes, and the `Show…` call returns once it has closed. The host's stand-ins answered at once with no focus change. Mario Kart applies the controller applet's answer only after that InFocus notification: its notification thread (`main+0x8ea560`, blocking `PopNotificationMessage`) sets a flag on 15 with state 1, and the per-frame `main+0x87b5d0` takes the flag before it applies the answer (`main+0x87b300`). Second: with fewer controllers than the game's minimum, the host answered success with the connected count. A Switch never gives that answer (its applet waits for controllers until the player closes it), and the game, which asks for two in 2P, opened the applet again.
- **Fix:** `hle_oe.c` counts open applets apart from the front end's focus. The game sees the front end's state, or 2 while an applet is open over a game in focus; each change of what it sees is one 15 (under focus modes 1 and 2, [Focus handling mode decides whether focus changes are notified](#focus-handling-mode-decides-whether-focus-changes-are-notified)). `DM_APPLET("name");` (`hle.h`) at the top of a stand-in holds the game out of focus until the stand-in returns: the controller applet (both overloads), strap guide and firmware update, `swkbd::ShowKeyboard`, the Mii editor, the user selector and creator, the error applets and the shop pages. Stand-ins that report the applet could not start (friends, web, the license notice, the album, amiibo) open none. The inline keyboard is left as it was: its applet draws into the game's own picture and is not believed to take focus (not checked). An instant open and close merges into one pending 15 that reads 1, which is all Mario Kart needs; a game that must see the 2 would need more. `ShowControllerSupport` with fewer players than the minimum (`ControllerSupportArg` +0) returns `ResultControllerSupportCanceled` (2202-3101), what the SDK's `ShowControllerSupportCore` (SDK 4.4.0 `sdk+0x24eeb0`) returns when the player closes the applet; Mario Kart goes back to its engine class menu, as on a Switch. `DM_OE_SCRIPT` now also starts for a game that only uses the blocking `PopNotificationMessage`.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) (4.0.0 and 4.0.1; GitHub issue #550).
- **Check:** `t_oe` and `t_hid` (`engine/host/tests`). On the Mac, from a save past the Mii pick: L+R at the title, Down, A (2P), A (Grand Prix), A (50cc). The log shows `oe library applet: controller support`, then `oe focus state → 2 (library applet open)` and `→ 1 (library applet closed)`, and the character select takes input. With one controller the applet logs `too few, closed as the player would (canceled)` once and the engine class menu comes back.

<!-- the error applet stand-ins on the big stack -->
### Error applet stand-ins on a small guest stack

- **Symptom:** SIGSEGV in the host's log line (`fprintf`) under `nn::err::ShowError`, when Mario Kart 8 Deluxe's local play shows an error.
- **Cause:** the game shows its errors from a thread with a 4 KiB stack; the stand-in's log line and `DM_APPLET`'s own lines need more. On hardware the call only starts the applet.
- **Fix:** every `nn::err` stand-in (`ShowError` with an `ErrorCode`, an `ErrorResultVariant` and a `Result`, the two version-mismatch errors, `ShowApplicationError`, `ShowNetworkServiceError`) runs on the big host stack (`HLE_FORCE_BIG`, `hle_offline.c`, `hle_misc.c`), as the [add-on content queries](#add-on-content-queries-on-a-small-guest-stack) do.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) 4.0.1, local play between two Android devices (2026-11-29).

<!-- the text check and the moved work buffer (issue 292) -->
### The software keyboard's text check and the argument layout of later SDKs

- **Symptom:** a game that checks the typed text with `swkbd::SetTextCheckCallback` never sees its callback called, so a name it would refuse goes through, or one it decides only in its callback is never decided; a game whose initial text lies in the work buffer at a moved offset gets a wrong initial text (found while looking for the cause of [`ngc::ProfanityFilter::GetContentVersion` reports a word list](#ngcprofanityfiltergetcontentversion-reports-a-word-list), which was the cause of that game's refused names).
- **Cause:** On hardware, when the player presses OK, the applet sends the text to the application and the SDK's `ShowKeyboard` calls the callback while the keyboard stays up (SDK 18.3.5 `GetInteractiveOutStorageCallback`, `sdk+0x3e2740`): the text in the `String` the game gave `ShowKeyboard`, its `+8` set to the text's size for the call; the callback writes a dialog text and returns 0 (accepted), 1 (show the dialog, the player edits again) or 2 (ask to confirm). The host's `ShowKeyboard` never called it. Second: the end of `ShowKeyboardArg` moved. The host read the work buffer (the initial text) at `+0x4d0`, where the SDK it was written against keeps it; SDK 18.3.5 keeps it at `+0x518`, and `+0x4d0` is the user data of the callback overload that takes one (flag `+0x3d0`, callbacks `+0x3d8` and `+0x4c8`).
- **Fix:** `hle_swkbd.c` reads these offsets off the SDK's own setters on the first keyboard (`swkbd_layout_read`: the `ldr` of the work buffer in `SetInitialTextUtf8`, the `str` / `strb` to `x0` in both `SetTextCheckCallback` overloads); an SDK without them keeps `+0x4d0` and no text check. With the flag set, the text goes into the game's `String` and the callback is called on the calling thread, with a host dialog buffer and `+8` set to 0x7D4 (the applet's whole text buffer, `GetRequiredStringBufferSize`; capped by the game's capacity). A refusal brings the input box back with the game's message as its subtitle and the text typed; a confirmation request is taken as confirmed (the box has no yes / no). With `DM_KBD` a refused text is a cancel. The log line `swkbd: ShowKeyboardArg work buffer at …; text check …` gives the layout found.
- **Check:** `engine/host/tests/t_swkbd.c` cases 8 to 14: the layout from hand-built setter shapes, the initial text at `+0x518`, a refusal then an accepted text, the overload with user data, `DM_KBD` and cancel on the second box.
- **Found on:** [STORY OF SEASONS: Grand Bazaar](../../games/0100DAE01E4C8000/README.md) (SDK 18.3.5): its name entry registers a callback, which accepts the name (`swkbd: the game's text check accepted the text`).

### The software keyboard blocks only its caller

- **Symptom:** the sound stutters and the input box lags while the player types a name (Octopath Traveler 0 on an iPhone: one 4.7 s frame, 5,035 wakeups a second instead of about 1,800, and no audio underruns).
- **Cause:** the host froze the guest clock while `swkbd::ShowKeyboard` was up (d2r-mobile's choice, so that monsters did not attack while the player typed). Unreal calls it off its game thread, so the game kept running, and every thread that waits on the clock spun while its audio mixing starved. On the Switch the applet blocks only the caller while the clock runs.
- **Fix:** the host now does the same (`hle_swkbd.c`). The iOS input box froze the clock a second time around its own wait (`front_ios.m`), so the first fix changed nothing on the phone (4,977 ms and 2,577 ms frames, 5,181 wakeups a second): look for every caller of `guest_clock_freeze_for`, the front ends included. The inline keyboard keeps the freeze: its game (Monster Hunter Rise) does not block on hardware at all, and the host's input box blocks it.
- **Found on:** [Octopath Traveler 0](../../games/01005270232F2000/README.md).
- **Check:** on the Mac `DM_KBD=<text> DM_TEST_SWKBD_HOLD_MS=8000` holds the keyboard up: frozen, 8.8 fps and 7,936 wakeups a second in that window; running, 30 fps and 1,788.

### The inline keyboard as a resident library applet

- **Symptom:** null read in `applet::CreateLibraryApplet` under `swkbd::InlineKeyboard::Initialize` (3D World, entering the save select after the character select).
- **Cause:** the inline keyboard is a resident library applet whose results arrive through `Calc`.
- **Fix:** `hle_swkbd.c` takes over every entry that touches the applet: `Appear` arms a request, and the next `Calc` asks for the text the way `ShowKeyboard` does (`DM_KBD`, else the front end's input box) and hands it to the game's changed-string and enter callbacks, or calls its cancel callback; `GetImage` reports no picture. `GetImageMemoryRequirement` is not a pure computation: it asks vi, hence the `vi::GetIndirectImageMemoryRequirement` hook ([vi layer and display calls without vi service objects](#vi-layer-and-display-calls-without-vi-service-objects)).
- **Found on:** [Super Mario 3D World + Bowser's Fury](../../games/010028600EBDA000/README.md).

### Inline keyboard window size, setters and callbacks

- **Symptom:** texture creation returns null right after the inline keyboard's `Initialize`, then a null read at `main+0x7713044`.
- **Cause:** the game makes three textures of `swkbd::InlineKeyboard::GetWindowSize`, and the host answered 0 × 0 (its creation function returns null for a size of 0, `main+0x77112b8`).
- **Fix:** it is 1280 × 720 as on hardware now. SDK 11 adds keyboard setters (window mode, key top alpha / scale / position, touch, hardware keyboard, user words, dictionaries; ignored) and two callbacks the applet makes from `Calc`: finished-initialize after `Initialize` and released-user-words after `UnsetUserWordInfo`. The host makes them on the next `Calc`.
- **Found on:** [Monster Hunter Rise](../../games/0100B04011742000/README.md).

### Inline keyboard text callbacks and `Calc` states

- **Symptom:** the hunter's name box stays empty, then stays open with the name in it (Monster Hunter Rise, character creation).
- **Cause:** the inline keyboard used to count every `Appear` as a cancel. The game also finishes the entry only when `Calc` returns 1 (ready / hidden) after a non-zero value (`main+0x6fb3e6c`); the hook returned nothing.
- **Fix:** the text arrives through the enter callback, whose argument is the text inline (`char16_t[502]`, the length at +0x3EC; the changed-string argument adds three cursor positions at +0x3F0..+0x3F8: `ikb_str_arg`, read off the game's callbacks at `main+0x6fb3910` / `main+0x6fb3afc`). `Calc` now returns 0 until initialization finishes, 3 while shown and 1 otherwise. `SetFinishedKeyboardCallback` is called on the `Calc` after `Disappear`. AppearArg's `textMaxLength` (+0x20) limits the text.
- **Found on:** [Monster Hunter Rise](../../games/0100B04011742000/README.md).

### `nn::ngc::ProfanityFilter` vtable and by-name overloads

- **Symptom:** `CRASH sig=10` at a heap address, called from `main+0x6bca160` right after the name was entered (Monster Hunter Rise); crash in `lmem::AllocateFromExpHeap` under `ngc::ProfanityFilter::MaskProfanityWordsInText` right after the character name is entered (DARK SOULS: REMASTERED); filter methods among the undefined imports with no hook, found from the import list before they were met (The Great Ace Attorney Chronicles).
- **Cause:** `nn::ngc::ProfanityFilter` is polymorphic and Monster Hunter Rise masks the name through its vtable (slot 8, `MaskProfanityWordsInText(int *, char16_t *, uint32_t)`). The constructor hook did nothing, so the object kept what the heap held. Other games call the methods by name: DARK SOULS: REMASTERED calls the UTF-16 overload (`EPiPtj`) by name, and the host had taken it over only in the filter's vtable, so the SDK's version ran on a filter whose word list the host never loaded; The Great Ace Attorney Chronicles calls `ngc::ProfanityFilter::MaskProfanityWordsInText(int *, char *, uint32_t)`, `SetMaskMode` and `Finalize` by name rather than through the vtable.
- **Fix:** the filter now gets a host vtable (`ngc_vtable` in `hle_misc.c`): each slot of the SDK's `_ZTVN2nn3ngc15ProfanityFilterE` is matched by address with the class's methods, and slots the loader already bound to forced take-overs keep them. The `unsigned short` and `char16_t` overloads are taken over by name too, as are the `char` overload, `SetMaskMode` and `Finalize` (`hle_misc.c`). Nothing is masked or reported.
- **Found on:** [Monster Hunter Rise](../../games/0100B04011742000/README.md) (the vtable); [DARK SOULS: REMASTERED](../../games/01004AB00A260000/README.md) (SDK 4.5.0; one boot: the UTF-16 overload by name); [The Great Ace Attorney Chronicles](../../games/010036E00FB20000/README.md) (SDK 10.4.1: the `char` overload, `SetMaskMode`, `Finalize`).

<!-- word list version 1 (issue 292) -->
### `ngc::ProfanityFilter::GetContentVersion` reports a word list

- **Symptom:** every name the player types is refused ("That name cannot be used"), whatever it is; the log shows `swkbd: … → OK '<name>'`, then `ngc: ProfanityFilter host vtable …`, and the game's refusal (STORY OF SEASONS: Grand Bazaar, issue 292).
- **Cause:** the host answered `GetContentVersion` with 0. The SDK asks the ngc service for the version of the word list, which a Switch always has (SDK 18.3.5 `sdk+0x39c3b8`). The game's name check (`main+0x2bd12d0`, through the Unity plugin's wrapper `main+0x10b750`, the filter's vtable slot 2) reads version 0 as "no filter" and reports a failure without checking the name (`main+0x2bd13bc` → `w22 = 1`, returned as `w22 | w21`).
- **Fix:** `hle_misc.c` answers version 1 for the host's empty word list; the checks still find nothing.
- **Found on:** [STORY OF SEASONS: Grand Bazaar](../../games/0100DAE01E4C8000/README.md) (SDK 18.3.5).

### `nn::ngc` China-region profanity check and mask

- **Symptom:** `[RED] sf: the game connects to service ngct:u itself, which the host does not serve`, then `Break#1 reason=0 Result=0xe15` from the SDK when the player name is entered after a race (Cruis'n Blast).
- **Cause:** `nn::ngc::CheckProfanityWordsInTextForPlatformRegionChina` and `MaskProfanityWordsInTextForPlatformRegionChina` are free functions, not `ProfanityFilter` methods. They go through `nn::ngc::t::Match`, which opens the `ngct:u` service, and the host does not serve it.
- **Fix:** both are taken over by name in `hle_offline.c`, next to the newer `ProfanityFilter` overloads: the check reports no profanity, and the mask leaves the text unchanged.
- **Found on:** Cruis'n Blast (0100B41013C82000, SDK 10, version 1.0.7; no profile in this repository).

## Display, window and operation mode

### `vi::CreateLayer` with the layer's size

- **Symptom:** SIGSEGV in `vi::CreateLayer(Layer**, Display*, int, int)` (`sdk+0x3f9bc4`, from SDL3's Switch video driver at `main+0x239304`).
- **Cause:** the overload with the layer's size; the host had only the two-argument one.
- **Fix:** it returns the static layer (`hle_vi.c`).
- **Found on:** [Absolum](../../games/0100A83022A22000/README.md) (SDK 18.3.2, FNA on .NET NativeAOT with SDL3; one boot each).

### `vi::CreateLayer` with `LayerCreationSettings` (SDK 22)

- **Symptom:** SIGSEGV at `sdk+0x44ea94` reading address 0, in `vi::CreateLayer`, right after `am::GetSelfController()`; the caller is the game's window setup (`main+0x978cb6c`).
- **Cause:** SDK 22 adds `CreateLayer(Layer**, Display*, const LayerCreationSettings*)`; the game builds the settings with the SDK's `LayerCreationSettings(int w, int h)` (`{w, h, 2}`, `sdk+0x4526a0`), and the SDK's `CreateLayer` asks the applet's self controller, which the host never made.
- **Fix:** the host takes it over like the sized overload (`hle_vi.c`): the static layer, and the size recorded for an EGL surface.
- **Found on:** [EA SPORTS FC 27](../../games/0100C49025D3E000/README.md) (SDK 22.2.0): 1920x1080.

### vi layer and display calls without vi service objects

- **Symptom:** SIGSEGV in `vi::SetLayerCrop`.
- **Cause:** the SDK's version dereferences vi service objects the host never made.
- **Fix:** `SetLayerCrop` only records the crop for the present ([The NVN present crops by the vi layer crop](rendering.md#the-nvn-present-crops-by-the-vi-layer-crop)); `DestroyLayer`, `CloseDisplay` and `vi::Finalize` are host no-ops. Also hooked: `vi::GetIndirectImageMemoryRequirement` (asked by the inline keyboard's `GetImageMemoryRequirement`, [The inline keyboard as a resident library applet](#the-inline-keyboard-as-a-resident-library-applet)); `vi::ListDisplays` (one display, "Default"; the game lists 10 into a stack buffer and does not read them, `main+0x808f08`), found from the import list before it was met.
- **Found on:** [The Legend of Zelda: Link's Awakening](../../games/01006BB00C6F0000/README.md) (SDK 8.2.0); [Super Mario 3D World + Bowser's Fury](../../games/010028600EBDA000/README.md) (SDK 10: `vi::GetIndirectImageMemoryRequirement`); [The Great Ace Attorney Chronicles](../../games/010036E00FB20000/README.md) (SDK 10.4.1: `vi::ListDisplays`).
<!-- named display opening uses the same host object as the default-display call. -->
- **Named display:** `vi::OpenDisplay("Default")` can fault on a null service pointer in the unhooked SDK implementation. The host opens that name using `OpenDefaultDisplay`, consistent with the display it advertises through `ListDisplays`. Found on Alien: Isolation (no profile; #1259): a null read at `sdk+0x3b65e4` in `nn::vi::OpenDisplay("Default")`.

### Switch 2 vi HDR, VRR and layer metadata calls

- **Symptom:** a call through null (`CRASH sig=11 addr=0 pc=0`) with `lr` just past a game call to a `vi::SetLayerNextHdr…Metadata` / `vi::QueryDisplayHdr…` / VRR import; in the SDK the call goes on to `vi2`, whose backend table (or layer object) is still zero.
- **Cause:** the Switch 2 SDK's `vi` versions forward to `vi2`, which is set up by the vi service the host replaces: its layer object and its dispatch table are never made.
- **Fix:** `hle_vi.c` (block "Switch 2 SDKs: HDR, VRR and extended swap intervals") answers them as an SDR display at a fixed refresh rate: HDR off, no VRR, layer metadata accepted with nothing to apply, the extended swap interval left to NVN's. Every `vi::` import a Switch 2 game's `main` has should be checked against the hooks before the first boot ([Listing a game's unhooked imports](#listing-a-games-unhooked-imports-before-they-are-met)).
- **Found on:** [Donkey Kong Bananza](../../games/040074A01BF12000/README.md) (`SetLayerNextHdrContentGamutMetadata`, `main+0x2036f4`); [Mario Kart World](../../games/0400C3F00006E000/README.md) 1.8.0 (`SetLayerNextHdrAdjustableBezierMetadata`, `main+0x959ae4`, at the world-map loading screen; the only `vi::` import of its `main` no hook named).

### Layer frame numbers

- **Symptom:** SIGSEGV in `android::Surface::getQueuedFrameNumber` under `nn::vi::GetLatestFrameNumber`.
- **Cause:** Unreal paces frames by the layer's frame number (`main+0x10140e8`); the SDK reads the vi service's surface, which the host never made.
- **Fix:** `hle_vi.c` answers with the frames presented so far; `ListFrameHistory` returns no entries.
- **Found on:** [Octopath Traveler 0](../../games/01005270232F2000/README.md).

### Default display panel identifier

- **Symptom:** SIGSEGV in `vi::GetDefaultDisplayPanelIdentifier` (`main+0xa9a4`, before the window).
- **Cause:** the SDK's version calls through the vi service object the host never made. The game reads a u32 kind and, from kind 2, 0x14 more bytes; anything else makes it use zeros.
- **Fix:** the host answers an all-zero identifier (`hle_vi.c`).
- **Note:** a passed TV latency calibration in this game is saved per TV panel identity, the host's all-zero one included ([TV latency calibration's late, beat-timed listening window](game-state.md#tv-latency-calibrations-late-beat-timed-listening-window)).
- **Found on:** [Rhythm Heaven Groove](../../games/0100D9F01D474000/README.md) (SDK 21.4.0, one boot).

### oe calls answered without an applet proxy

- **Symptom:** the first boot crashed in `oe::DisableAlbumImageTakenNotification`: a null read at `sdk+0x338070`, the first call in `nnMain` (`main+0x6b188c`); enabling those notifications also gives a null read at `sdk+0x33b0f0` (Xenoblade Chronicles 3); other `oe` calls that reach am, found in the imports before they were met.
- **Symptom:** a null read at `sdk+0x36ec60` in `oe::EnableAlbumImageTakenNotification`, called from `nnMain` (`main+0x286268`).
- **Fix:** `EnableAlbumImageTakenNotification` uses the same host implementation as the disable call: no system-album notifications are produced. Found on [Mario + Rabbids Sparks of Hope](../../games/0100317013770000/README.md) (SDK 13.3.5); the next boot reaches the NVN frame loop.
- **Cause:** the SDK asks am through the applet proxy the host never made.
- **Album notification enable:** `oe::EnableAlbumImageTakenNotification` follows the existing disable takeover. The host produces no Horizon album captures, so enabling notifications produces no messages. Found on [Xenoblade Chronicles 3](../../games/010074F013262000/README.md) (SDK 12.3.9, `main+0x127fac4`).
- **Inactivity extension:** `oe::GetUserInactivityDetectionTimeExtensionMode` also reads the absent SelfController (`sdk+0x3391f0`, after Xenoblade Chronicles 3's opening movie). The host retains the requested mode: 0 initially or when either setter receives false, 1 for `SetUserInactivityDetectionTimeExtended(true)`, 2 for its `Unsafe` form. The boolean query is mode != 0, matching SDK 12.3.9's implementation. This state does not make the host turn the screen off. `t_oe` checks both setters and both queries.
- **Fix:** hooked (`hle_oe.c`): `oe::DisableAlbumImageTakenNotification`; `oe::IsInStoreDemoModeEnabled` (no); `oe::GetDefaultDisplayResolution` and its change event; `oe::SendServerMaintenanceOverlayNotification`; `oe::SetUserInactivityDetectionTimeExtendedUnsafe`; `oe::GetPerformanceConfiguration`; `oe::SetAlbumImageOrientation`; `oe::Begin` / `EndAutoSleepDisabledSection` and `IsAutoSleepDisabled` (counted); `oe::ExecuteProgram` (a new process on Android, see [Starting another program of the application](#starting-another-program-of-the-application); logged red elsewhere). The ones with a symptom of their own follow: [The startup logo](#the-startup-logo), [Copyright frame buffer overlay](#copyright-frame-buffer-overlay), [Applet resource user ID, launch parameters and VR mode](#applet-resource-user-id-launch-parameters-and-vr-mode), [CPU overclock calls without an apm session](#cpu-overclock-calls-without-an-apm-session), [Focus handling mode decides whether focus changes are notified](#focus-handling-mode-decides-whether-focus-changes-are-notified).
- **Found on:** [Monster Hunter Rise](../../games/0100B04011742000/README.md) (SDK 11: `GetDefaultDisplayResolution`, `SendServerMaintenanceOverlayNotification`); [13 Sentinels: Aegis Rim](../../games/01003FC01670C000/README.md) (SDK 11: `SetUserInactivityDetectionTimeExtendedUnsafe`); [Super Mario 3D World + Bowser's Fury](../../games/010028600EBDA000/README.md) (SDK 10: `GetPerformanceConfiguration`, `SetAlbumImageOrientation`); [DRAGON QUEST XI S](../../games/01006C300E9F0000/README.md) (SDK 7.3.2: the auto-sleep calls); [Octopath Traveler 0](../../games/01005270232F2000/README.md) (`oe::ExecuteProgram`); [The Great Ace Attorney Chronicles](../../games/010036E00FB20000/README.md) (SDK 10.4.1, Capcom's MT Framework: `DisableAlbumImageTakenNotification`, then `IsInStoreDemoModeEnabled` from the import list); [Donkey Kong Country: Tropical Freeze](../../games/0100C1F0051B6000/README.md) (SDK 4.4.0: `GetUserInactivityDetectionTimeExtensionMode`, a null read at `sdk+0x15b73c` when the first level's cinematic camera starts, `CScreenDimmingUtil::DisableScreenDimming`). After all of its fixes The Great Ace Attorney Chronicles runs its frame loop at 30 fps; the black screen it showed was its textures, never uploaded (CPU-written textures, the profile's `tex_flush_upload` and `tex_dirty_upload`: [Mapped-range flushes taken as uploads (`tex_flush_upload`)](nvn-objects.md#mapped-range-flushes-taken-as-uploads-tex_flush_upload), [CPU writes with no flush, caught by page protection (`tex_dirty_upload`)](nvn-objects.md#cpu-writes-with-no-flush-caught-by-page-protection-tex_dirty_upload)).

### The Switch 2's graphics scale sizes Mario Kart World's 3D scenes

- **Symptom:** Mario Kart World 1.8.0 on the phone draws its 3D scenes at 1920x1080 handheld and 2560x1440 → 2048x1152 docked whatever the launcher's Game resolution says (`[RED] DM_WINDOW_SIZE=1920x1080: the profile has no window_fn row …`), and its swap chain stays 3 × 3840x2160 in both modes; only the window crop (`[nvn] WindowCrop`) follows the mode.
- **Cause:** the game's window is not the size it renders at. Its display state takes the Switch 2 graphics scale from `nn::oe::GetCurrentGraphicsScale` (`main+0x8728f4` in 1.8.0, beside the operation and performance modes) and sizes every scene by it and by the operation mode; the final composite stretches the scene into the crop of its 3840x2160 window. The host answers scale 0 handheld and 1 docked, which are the game's two largest sizes. A `window_fn` row would change only the swap chain. The game has no `movz` / `ret` getter pair for 3840x2160.
- **Fix:** `DM_GRAPHICS_SCALE=0`, `1` or `2` (`hle_oe.c` `gfx_scale`) answers that scale in every operation mode. `oe::GetGraphicsScalingParameters` answers the matching 10, 20 or 30, so the SDK's two queries agree. Without the switch the scale follows the operation mode as before. The log says `oe: graphics scale 2 in every operation mode (DM_GRAPHICS_SCALE)`. On a phone it is set through a game's own settings lines or `env.txt`. Other Switch 2 games read the scale differently: Donkey Kong Bananza keeps it as a quality tier ([its note](../../games/040074A01BF12000/README.md)), so the switch is a per-game choice, not a default.
- **Found on:** [Mario Kart World](../../games/0400C3F00006E000/README.md) 1.8.0 ([Render resolution (Android; 1.8.0)](../../games/0400C3F00006E000/README.md#render-resolution-android-180)); [The Legend of Zelda: Ocarina of Time](../../games/0400486024DEC000/README.md#render-size) (update v131072: the same display state, a size table indexed by mode and scale at `main+0x112c5e0`; found by disassembly, phone check open). The scale also changes while the game runs: [Graphics scale changes while the game runs (message 300)](#graphics-scale-changes-while-the-game-runs-message-300).

### Graphics scale changes while the game runs (message 300)

- **Symptom:** a game that sizes its scenes by the graphics scale kept the size it started with: Game resolution applied only at the next start, and an operation mode change in play (`dm_set_opmode`, `DM_OE_SCRIPT=opmode=…`) reached the game's mode but never its scale, though the host's answer to `oe::GetCurrentGraphicsScale` followed the mode.
- **Cause:** the console posts applet message 300 when the graphics scale changes, as 30 for the operation mode and 31 for the performance mode. The Switch 2 SDK's notification handlers take 300 to `oe::GetCurrentGraphicsScale`: Mario Kart World 1.8.0 (`main+0x29957b8`, stored at +0x128 of its applet state, which a per-frame copy at `main+0x36ac10` hands on under the same mutex), Ocarina of Time (`main+0x3bc038c`) and Splatoon Raiders (`main+0x3e91528`), whose shared framework stores it at +0x2c and sets bit 0x100 of its change mask (bit 1 for the mode); all three turn it on with `oe::SetGraphicsScaleChangedNotificationEnabled`. The host kept that switch as a no-op, read the scale once and never queued 300.
- **Fix:** `hle_oe.c` keeps the scale as runtime state beside the operation mode: `oe_state_set` stores the whole new state first, then queues 30 and 31 for a mode change and 300 for a scale change (a mode change changes the scale too while it follows the mode), each only when the game turned it on; 300 is merged while queued like 15, 30 and 31. A mode change also signals the default display resolution change events the game asked for. `nxhost_graphics_mode_set(scale, mode)` is the launcher's entry: the in-game panel's Resolution row sends the choice's `graphics_scale` row (`Profile.resolutionLive`; -1, -1 for Original without a row, the game's own) and saves the same per-game setting. The Vulkan present takes the window crop each frame (`vka_present.c`), so the new crop needs nothing more there. `DM_OE_SCRIPT=gscale=2@30` changes it on a schedule. The log says `oe: graphics scale setting …` and `oe notification popped by the game: 300`. Games whose Game resolution is a `window_fn` row (written into the code at load) still take it at the next start, and the panel says so.
- **Found on:** [Mario Kart World](../../games/0400C3F00006E000/README.md#render-resolution-android-180), [The Legend of Zelda: Ocarina of Time](../../games/0400486024DEC000/README.md#render-size) and [Splatoon Raiders](../../games/0400380020056000/README.md#android) (found by disassembly 2026-11-10; whether each resizes its scenes on the phone is open).

### The startup logo

- **Symptom:** abort in `nn::sm::Initialize` under `nn::oe::FinishStartupLogo`, right after the first frames.
- **Cause:** it reaches the applet proxy through `am::GetApplicationFunctions`.
- **Fix:** the host has no startup logo: a no-op hook (`hle_oe.c`).
- **Found on:** [Metroid Dread](../../games/010093801237C000/README.md).

### Copyright frame buffer overlay

- **Symptom:** null read in `oe::InitializeCopyrightFrameBuffer`, right after the window setup.
- **Cause:** the copyright frame buffer is an overlay the system draws only into screenshots and recordings; the SDK hands it to am as transfer memory.
- **Fix:** `InitializeCopyrightFrameBuffer`, `SetCopyrightImage` and `SetCopyrightVisibility` are host no-ops (`hle_oe.c`).
- **Found on:** [Hyrule Warriors: Age of Calamity](../../games/01002B00111A2000/README.md) (SDK 9.6).

### Applet resource user ID, launch parameters and VR mode

- **Symptom:** SDK 20 calls that reach a service, each one boot; SDK 20's `OpenAudioRenderer` aborts on an ARUID of 0.
- **Cause:** the SDK's own `applet::GetAppletResourceUserId` returns 0 without am, and SDK 20's `OpenAudioRenderer` aborts on that.
- **Fix:** `applet::GetAppletResourceUserId` reports 0x80; the VR-mode calls (`pl::IsVrMode` / `BeginVrMode` / `EndVrMode`; `BeginVrMode` returns 0xd08e, the SDK's own refusal); `pctl::CheckStereoVisionPermission` (bool, not permitted: the host has no VR display); `oe::TryPopLaunchParameter` (none, unless another program handed one over: [Starting another program of the application](#starting-another-program-of-the-application)) ([The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) 1.9.0, SDK 20.5.22). `oe::GetPreviousProgramIndex` reports −1: launched from the home menu ([The Legend of Zelda: Tears of the Kingdom](../../games/0100F2C0115B6000/README.md) 1.4.3).
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md), [The Legend of Zelda: Tears of the Kingdom](../../games/0100F2C0115B6000/README.md).

### Starting another program of the application

- **Symptom:** a multi-program application's choice goes nowhere: `[RED] oe::ExecuteProgram(1, 80 bytes of parameters): the host runs only this program; the game carries on`, and the game stays in its menu (or calls it again every frame).
- **Cause:** `oe::ExecuteProgram(n, parameter, size)` ends the program and starts program n of the same application (n may be the same one, to restart it); the program started reads the parameter with `oe::TryPopLaunchParameter`. The host starts once per process with one program's code, so it cannot switch inside the process.
- **Fix:** a new process (`hle_oe.c`). The Android launcher registers `nxhost_exec_program_callback` (`nxlaunch.c`). On the call the host stops audio and graphics on a plain host thread and asks the launcher: `GameActivity.executeProgram` writes the parameter to a cache file, releases the save lock and starts `ProgramSwitchActivity` in the launcher's process; the host then exits as a graceful exit does (`_exit(0)`, 1.5 s at most). The relay waits for the old process to end (`GameActivity` is single-task and the host starts once per process), finds program n (`Edition.program`: the library's card of its title ID, the application's with n in the low byte, else program n of the card's dump folder with its pack) and starts it with `DM_LAUNCH_PARAM=<file>`, the same player, on the same display. Before the start it writes the program's own env lines as Play from the library does (`GameEnv.ensureBuildId`: `PN_BUILD_ID`, only when the game files are that program's own, as a `.nup` of program n); the shared fonts and the Miis come with the start itself (`OwnEnv`). A save commit is atomic (a clone, then a rename), so the exit cannot leave half a save. The launcher refuses (no game screen, a shader capture, a Local Play room) and then the game carries on. With no callback (Mac, iOS) the call is logged red, as before. Each program needs its own profile and pack.
- **Found on:** Assassin's Creed: The Ezio Collection (`0100670014482000`): the collection menu (program 0) starts Assassin's Creed II with `ExecuteProgram(0, …, 100)` (`/launcher:off /gamesoundlanguage:en /gamemenulanguage:en /gamerewardsPurchased:0  /world:TitleScreen`), Brotherhood and Revelations with `ExecuteProgram(1, …, 80)` and `(2, …, 80)`; each game's "back to the collection" calls `ExecuteProgram(0, "/launcher:on … /backfromgame")`. [FINAL FANTASY RESONANCE (Asian release)](../../games/0100B8A026F14000/README.md) restarts itself with `ExecuteProgram(0, 39 bytes)` after a voice-language change.

### CPU overclock calls without an apm session

- **Symptom:** a null read in `sdk+0x35258` (apm's session) in `oe::IsCpuOverclockEnabled`, the first call in `nnMain`; null read at `sdk+0x362b8` (`apm::SetCpuOverclockEnabled`) in the first calls of `nnMain` (`main+0x2e1e4c`).
- **Cause:** `oe::IsCpuOverclockEnabled` and `oe::SetCpuOverclockEnabled(bool)` go through the apm session the host never opened.
- **Fix:** `oe::IsCpuOverclockEnabled` is hooked; for `SetCpuOverclockEnabled` the host keeps the flag and the query reports it (`hle_oe.c`); it does not scale clocks.
- **Found on:** [Monster Hunter Rise](../../games/0100B04011742000/README.md) (SDK 11: `IsCpuOverclockEnabled`); [Taiko Risshiden V DX](../../games/0100346017304000/README.md) (SDK 12.3.3: `SetCpuOverclockEnabled`).

### Focus handling mode decides whether focus changes are notified

- **Symptom:** the game freezes after switching apps and back, picture still, sound on; the main loop waits in its pause handshake (`main+0x5d10d4` / `main+0x5cea68`). Mac repro `DM_OE_SCRIPT=bg=1@20,bg=0@25`.
- **Cause:** the game's own pause deadlocks. The game set focus handling mode 3. The SDK (`oe::SetFocusHandlingMode`, SDK 18 `sdk+0x3c5770`) turns modes 0 and 3 into "no focus notifications, the system suspends the game out of focus"; only 1 and 2 notify. The host sent message 15 anyway, and Galaxy 2's Wii layer ran a pause the console never triggers.
- **Fix:** `hle_oe.c` now queues 15 only under modes 1 and 2 (or when no mode was set).
- **Found on:** [Super Mario Galaxy 2](../../games/0100FD8022DAA000/README.md) (one of two causes of the freeze; the other is [Guest clock reads wait while the app is in the background](#guest-clock-reads-wait-while-the-app-is-in-the-background)).
- **Note:** modes seen: 1 Monster Hunter Rise; 2 Wonder, Breath of the Wild, Tears of the Kingdom, Link's Awakening, Cuphead; 3 Galaxy, Galaxy 2, 3D World, Odyssey.

### Album calls fail with no album

- **Symptom:** abort in `sm::Initialize` under `capsrv::InitializeForApplication` (`album::Initialize`); calls that reach the album service, found in the imports before they were met.
- **Fix:** with no album they fail: `album::Initialize` (saving to the album now fails, `hle_offline.c`); SDK 7's `album::SaveScreenshot` without an orientation (fails); SDK 20's `SaveAndShareScreenshot` with a share ID and `GetSharePostedLastUrl`; `album::SaveCurrentScreenshot`.
- **Found on:** [Monster Hunter Rise](../../games/0100B04011742000/README.md) (SDK 11: `album::Initialize`); [DRAGON QUEST XI S](../../games/01006C300E9F0000/README.md) (SDK 7.3.2: `album::SaveScreenshot`); [Animal Crossing: New Horizons](../../games/01006F8002326000/README.md) (SDK 20.5.4: the sharing calls); [Pokémon Legends: Z-A](../../games/0100F43008C44000/README.md) (19.3.11: `SaveCurrentScreenshot`).

## Accounts, network, shop and parental controls

### Account, friends, play data and Nintendo Account calls

- **Symptom:** a null read at `sdk+0x336ccc` in `pdm::QueryApplicationPlayStatistics` (Pokémon Sword, the second boot); undefined `nn::account::` / `nn::friends::` imports with no hook, found from the import list ([Listing a game's unhooked imports before they are met](#listing-a-games-unhooked-imports-before-they-are-met)) before they were met.
- **Fix:** hooked (`hle_account.c`, `hle_friends.c`, `hle_offline.c`): `account::ListAllUsers`; `account::PushOpenUsers` (nothing to hand over); `account::LoadCachedNintendoAccountInfo` (fails: no Nintendo Account; Big Brain Academy then skips the birthday and country getters); `friends::GetBlockedUserList`, `DeclareOpen` / `DeclareCloseOnlinePlaySession` (unavailable); `friends::StartFacedFriendRequest` / `StartSendingFriendRequest` (fail); the Nintendo Account request's `GetAuthorizationCode` and `GetState` (both fail, as `GetIdToken`); `pdm::QueryApplicationPlayStatistics`, which asks how often this user launched two other games and reads only the launch count, so each is never played.
- **Also:** the overload without a user (`pdm::QueryApplicationPlayStatistics(ApplicationPlayStatistics*, const ApplicationId*, int)`, which returns how many entries it wrote): PICROSS S4 to S9 ask it at boot for the earlier PICROSS S games and crashed on the SDK's null pdm session (`QueryApplicationPlayStatistics+0xb4`, `sdk+0x387124` on S4 1.4.2). Hooked in `hle_offline.c` with the same answer, never played.
- **Found on:** [Super Mario 3D World + Bowser's Fury](../../games/010028600EBDA000/README.md) (SDK 10, `ListAllUsers`); [Octopath Traveler 0](../../games/01005270232F2000/README.md) (`PushOpenUsers`); [DRAGON QUEST XI S](../../games/01006C300E9F0000/README.md) (the friends calls); [DRAGON QUEST VII Reimagined](../../games/0100A9D01C446000/README.md) (the Nintendo Account request); [Pokémon Sword](../../games/0100ABF008968000/README.md) (SDK 7, `pdm`); [The Great Ace Attorney Chronicles](../../games/010036E00FB20000/README.md) (SDK 10.4.1: the friend requests); [Big Brain Academy: Brain vs. Brain](../../games/0100620012D6E000/README.md) (SDK 11.4.3: `LoadCachedNintendoAccountInfo`).
- **Note:** [Super Mario Odyssey](../../games/0100000000010000/README.md)'s `account::OpenPreselectedUser` and `account::GetLastOpenedUser` are in [SDK calls that open a system service through sm](#sdk-calls-that-open-a-system-service-through-sm); SDK 6's `OpenPreselectedUser` in [SDK 6's `account::OpenPreselectedUser` returns a Result](#sdk-6s-accountopenpreselecteduser-returns-a-result); SDK 4's `GetBlockedUserList` without a `Uid` in [SDK 4's `friends::GetBlockedUserList` without a `Uid`](#sdk-4s-friendsgetblockeduserlist-without-a-uid); the save thumbnail calls in [Directory, file data cache and save-thumbnail calls](#directory-file-data-cache-and-save-thumbnail-calls).

<!-- nxnative 84e63860 -->
### `account::GetUserId` copies the Uid of any handle

- **Symptom:** a second controller ends the game with `FATAL account::GetUserId: the handle was not issued by the host (0x2)`, at boot with both connected or when the second joins during play (EA SPORTS FC 27 1.8d.6523; the FC 26 patch reports `(0x8)`).
- **Cause:** the host checked the handle's third word against the marker its own open calls write. The SDK's accessor never reads that word: FC 27's `nn::account::GetUserId` (`sdk+0x1c0040`) calls `detail::GetUserId` (`sdk+0x1bede0`, `ldp x8, x1, [x0]; mov x0, x8; ret`), stores the 16 bytes and returns 0. For a second controller's player FC 27 passes a handle it built and never filled (`main+0x1f638b0`; words `0x7012222b20 0x400000001 0x2`), so on a console the call succeeds and returns those bytes.
- **Fix:** `GetUserId` copies the Uid and returns 0 for any handle, as the SDK does (`hle_account.c`); the open calls still write the marker, which nothing checks. `t_account` covers the host's handle and built handles with third words 2, 8, 0 and all ones. Ported from nxnative 84e63860.
- **Found on:** [EA SPORTS FC 27](../../games/0100C49025D3E000/README.md) (1.8d.6523; GitHub issue #239 on a Lenovo Legion Tab with an Xbox and a DUALSHOCK 4 controller; upstream checked two DualSense controllers on a Mac and an iPad Air M4).

### Mii database answered by the host

- **Symptom:** `[RED] sf: the game connects to service mii:e … mii:u itself`, then an abort.
- **Cause:** `nn::mii::Database` keeps an `IDatabaseService` of the mii service at +0 (`Database::Initialize`, `sdk+0x1c5664`), and `AppendMii` / `ShowMiiEdit` start the MiiEdit applet.
- **Fix:** `hle_mii.c` takes over the public methods: a console with no Mii of its own (an empty database: no index, nothing to update) that still has the six default Miis every console has. A CharInfo the host builds is the default Mii's parameters with Switch common colours, a create ID with version 4 and variant bits (fixed per default Mii, so a saved choice finds the same Mii; fresh for `BuildRandom`, which the title's demo race calls for 12 racers) and the nickname "no name"; every field is within `CharInfoRaw::Verify`'s ranges (`sdk+0x1b68c8`). The Mii editor is cancelled (0xE7E, which `ShowMiiEdit` itself treats as success).
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) (4.0.0, SDK 4.4.0; one boot). The game asks for the default Miis with `Get(…, 6, SourceFlag 2)` and never reads the count (`main+0x81e954`): its boot-time list of Mii icons (`main+0x419dc8`) builds a head model for each of the six, and zeroed entries failed the model's `CharInfoAccessor::IsValid` (`CharModel::Initialize` returned 0xd67e, `main+0x8f15b0`) and crashed at `main+0x8f152c`.
- **Note:** the heads' model data is a stand-in with every part empty ([System data stand-in for the MiiModel archive](#system-data-stand-in-for-the-miimodel-archive)).

### Shop service accessors

- **Symptom:** the abort with no message (`SVC 0x15` / `0x1f` / `0x21` placeholders, then `Break` with `sm::Finalize` under `ShopServiceAccessServer::Proxy::Initialize`) from `ec::InitializeForShopServiceAccessors`, called from Unreal's `FOnlineSubsystemSwitch::Init` at the start of `nnMain`.
- **Cause:** the shop service accessor library reaches the shop service.
- **Fix:** the library init succeeds with nothing to set up, an accessor never initializes, and its async response is complete at once with no data (`hle_misc.c`); the accessor and response are stubbed whole because the SDK's destructor aborts unless `Finalize` succeeds. Also hooked: `ec::FinalizeForShopServiceAccessors`, the shop response's `Cancel` and `GetErrorCode`, and `ec::ShowShopSubscriptionDetails`.
- **Found on:** [DRAGON QUEST XI S](../../games/01006C300E9F0000/README.md) (SDK 7.3.2: the game then runs its opening movie at 30 fps); [DRAGON QUEST VII Reimagined](../../games/0100A9D01C446000/README.md) (SDK 19.3.1: `FinalizeForShopServiceAccessors`, `Cancel`, `GetErrorCode`, `ShowShopSubscriptionDetails`, found by the import list).
- **Note:** the shop's `Show…` pages are under [System applets opened by `Show…` calls](#system-applets-opened-by-show-calls).

### Offline purchased-item notifications

- **Symptom:** a purchase watcher crashes in `nn::ec::InitializePurchasedEvent` after account selection, before it can wait for a notification.
- **Cause:** the guest SDK initializer uses an add-on-content service object that the offline host never opened.
- **Fix:** the purchased-item queue is empty offline. Its notification is a persistent, unsignalled system event that guest threads can wait on. Popping either form of purchased-item info returns false without writing a record.
- **Found on:** [Super Kirby Clash 1.0.1 (#987)](https://github.com/seedds/nxnative/issues/987), SDK 7.4.0; [Star Fox](../../games/0400E88025B1A000/README.md), SDK 21.4.4.

### Parental controls and free communication

- **Symptom:** abort in `nn::sm::Initialize` under `nn::pctl::IsFreeCommunicationAvailable` (Engage, entering its first battle map).
- **Cause:** the SDK connects to the parental-control service through `sm`.
- **Fix:** the host answers it like the other free-communication calls: not available by default (`hle_misc.c`). `pctl::CheckFreeCommunicationPermission` is refused unless an [opt-in co-op node](#opt-in-ldn-sessions-and-virtual-udp-sockets) exists.
- **Found on:** [Fire Emblem Engage](../../games/0100A6301214E000/README.md); [DRAGON QUEST XI S](../../games/01006C300E9F0000/README.md) (`CheckFreeCommunicationPermission`).
- **Note:** `pctl::CheckStereoVisionPermission` is under [Applet resource user ID, launch parameters and VR mode](#applet-resource-user-id-launch-parameters-and-vr-mode).

### Network interface, LDN, socket and play report calls

- **Symptom:** play report calls met entering the save select (3D World); undefined `nn::ldn::` / `nn::socket::` imports with no hook, found from the import list before they were met (Big Brain Academy).
- **Fix:** hooked (`hle_net.c`, `hle_offline.c`): the `nifm` IP queries with SDK 10's `socket::InAddr` / `in_addr` mangling; `prepo::AddSessionId` / `AddInternetConnectionStatus`; `ldn::GetNetworkConfig`; SDK 11's socket overloads with plain `sockaddr` / `int` arguments (`Connect`, `Accept`, `GetSockName`, `Get` / `SetSockOpt`, `Fcntl`, `Recv`, `Send`).
- **Found on:** [Super Mario 3D World + Bowser's Fury](../../games/010028600EBDA000/README.md) (SDK 10: `nifm`, `prepo`); [Big Brain Academy: Brain vs. Brain](../../games/0100620012D6E000/README.md) (SDK 11.4.3: LDN, sockets).

### Opt-in LDN sessions and virtual UDP sockets

- **Symptom:** a game cannot open a local-wireless session or exchange datagrams with a compatible host while `nn::ldn` and `nn::socket` receive the host's offline answers.
- **Cause:** the platform's local-wireless service and its BSD datagram sockets need a shared session transport; allowing parental-control communication alone does not provide one.
- **Fix:** the optional portable co-op module connects `nn::ldn` state, session and event calls with virtual UDP BSD descriptors (`hle_coop.c`, `hle_offline.c`, `hle_net.c`). Only an explicitly enabled, valid `DM_COOP` creates a node. Unset, empty, `off` or `0` leaves the existing offline answers, including `ENETDOWN`; a build without the module also stays offline. Configuration is read once per process, so restart the game to apply changes. This is local wireless over IP, not general Internet access, and the host has no title-ID gate.
- **Settings:** `DM_COOP=auto[:<port>]`, `join:<IPv4>[:<port>]` or `host:<port>` selects the protocol role. The Android launcher exposes only joining on profiles that opt in, and since 0.2.0 it writes `DM_COOP=auto` on every plain start of a game that gets Play together (Peanuts Local's ready start, `LocalStart`), with that start's `DM_COOP_MODS`: `DM_COOP` being set no longer says a player chose local play (see the next entry). `DM_COOP_INTERNET=1` permits non-LAN endpoints, including Tailscale; a joining peer also needs `DM_COOP_ROOM`. The module authenticates with the room code but does not encrypt game traffic. See the [game instructions and verification limits](../../games/0400A3A01EE4C000/README.md#link-play-on-android) before using a mode.
- **Compatibility:** peers check the game build and gameplay-mod fingerprint during discovery and joining. Mismatched hosts are filtered and joins are refused; the [Pokopia instructions](../../games/0400A3A01EE4C000/README.md#joining-a-pc-host) describe the vanilla PC settings needed by the Android adapter.
- **Existing descriptors:** mixed `Poll` and `Select` serve both the virtual sockets (from descriptor `0x100`) and host eventfds; eventfd-only and empty waits retain their offline behavior. State-event bindings retain their event lifetime so a delayed co-op callback cannot signal an event object reused after destruction. Free-communication permission is granted only while a co-op node exists (`hle_misc.c`).
- **Dependency:** Android host CMake takes `NX_COOP_VENDOR_DIR`; no `coop.h` builds with `NX_COOP_VENDOR=0`, while a header with a missing required source file fails configuration. The module is Peanuts Co-op, `engine/peanuts/coop` (its README: the files, how the host uses it, the protocol). <!-- Peanuts Co-op --> Its diagnostic logs can expose addresses, room codes and node IDs; redact them before sharing.
- **Found on:** [Pokémon Pokopia](../../games/0400A3A01EE4C000/README.md#link-play-on-android) (update 655360): earlier Android-to-PC joins over Wi-Fi and Tailscale; on `android` base `0bac816c` (2026-11-12), the Fold 7 on Turnip joined a Recompia 0.10.3 PC host over LAN with room authentication. Movement in both directions, normal visitor return home and subsequent host session shutdown were verified. Reconnection and current-source WAN/Tailscale traversal were not retested.

### Code that asks whether a console without the same mods may join

- **Symptom:** since app 0.2.0, Mario Kart 8 Deluxe 4.0.1 with CTGP Deluxe on shows only the game's own cups and the Booster Course Pass's in the cup select: R never reaches the 16 extra cups. The mod loads: the run log has `mk8 cups: 16 extra cups (64 tracks from ID 123)`, and also `env DM_COOP=auto`.
- **Cause:** the CTGP mod library leaves the extra cups' pages out while a console without the mod may be in the room, as that console has no track 123. It read that as "`DM_COOP` is set". Since 0.2.0 every plain start of a game that gets Play together writes `DM_COOP=auto` (the entry above), so the pages were gone in every start. `DM_COOP=off`, a player's own line, counted as set too.
- **Fix:** `pages()` in `engine/mods/ctgp/mk8_cups.c` reads `DM_COOP` as `hle_coop.c` `node_make` does: unset, empty, `off` and `0` are off, and the pages are there. With local wireless on, the pages stay while the start's `DM_COOP_MODS`, read as `c_mods` reads it, is not zero. The co-op module lets in only a console with the same value (`cldn_host_join`, on every way in), and the value covers every RomFS file of the mod, its cups table among them. Zero is also the value of a console with no mods at all, so the pages go then. Any code that must know whether a console without the same mods may join reads `DM_COOP_MODS` this way, never `DM_COOP` alone. `tests/test_ctgp_cups_local.py` holds `pages()` to `hle_coop.c`'s own lines over a table of values and runs the library's unit tests in CI.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md#extra-cups-android) 4.0.1 with CTGP Deluxe on app 0.2.0 (GitHub #2546, #2619, #2326; two players' run logs with `DM_COOP_MODS=b7164037d39b8917`); fixed in #2625, for 0.2.1.

<!-- the play history key in local play -->
### The play history key in local play

- **Symptom:** Mario Kart 8 Deluxe as the local host creates its network, closes it four frames later and shows "data transmission error"; it sends nothing.
- **Cause:** Pia's `CreateMeshJob` (`main+0x989cb0`) asks `nn::friends::GetPlayHistoryRegistrationKey` for each local player, and the host's friends stand-in failed it: `CreateMeshJob::CompleteFailure` reported 0x6c65 and the session destroyed the network. On a console the friends service makes the key from local data, with no network, and the peers register it with `AddPlayHistory`.
- **Fix:** while a co-op node exists ([above](#opt-in-ldn-sessions-and-virtual-udp-sockets)), `hle_friends.c` makes a key in the console's layout (Ryujinx's `FriendService`, command 10700: type 0x101, the bool argument, the user's UUID at 0x10, then an HMAC that nothing here checks, left zero) and both `AddPlayHistory` overloads succeed (`hle_friends.c`, `hle_offline.c`); without a node they fail as before. The UUID is FNV-1a over the Uid and `DM_UID`, so it differs between devices whose first users share a Uid.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) 4.0.1, local play between two Android devices (2026-11-29).
- **Check:** `t_net_coop` (`engine/host/tests`).

### Local wireless crashes in SetWirelessControllerRestriction

- **Symptom:** Super Smash Bros. Ultimate, started with Peanuts Local (host or join), crashes when it opens Local Wireless: a null read at `sdk+0x2bd944`, called from `main+0x16a5f34`, right after the log's `h_ldn_Init -> 0` and `h_ldn_State -> 0x1`.
- **Cause:** the game calls `nn::ldn::SetWirelessControllerRestriction` after `nn::ldn::Initialize`. `Initialize` is hooked and that call was not, so it ran the SDK's own code, which loads a service object that only the SDK's own `Initialize` makes.
- **Fix:** hooked (`hle_offline.c`): it succeeds while a co-op node exists ([above](#opt-in-ldn-sessions-and-virtual-udp-sockets)) and fails without one, as the other `nn::ldn` calls do. There is no radio to share with wireless controllers here, so it sets nothing.
- **Found on:** [Super Smash Bros. Ultimate](../../games/01006A800016E000/README.md), local play between an AYN Thor (host) and a Galaxy S26 Ultra (station), 0.1.11 with this hook (2026-12-10).
- **Check:** `t_net_coop` (`engine/host/tests`); `h_ldn_WlCtl -> 0` in each device's log.

### Local play drops a player in the middle of a race on devices with different panels

- **Symptom:** in Mario Kart 8 Deluxe's local play between two Android devices, the lobby and the race start work, then one player leaves the room in the middle of the race (station: `Close`, then `ldn: state 5 -> 4`, the game's own disconnect reason 1; host: `node 1 left`). Every datagram arrived; nothing in the network failed.
- **Cause:** the host's pacing clocks (acquire pacer, frame limiter, vi vsync event) ticked in whole refreshes of each device's measured panel (`DM_VK_PACE_PANEL`). Two 120 Hz panels measured at 121.80 and 118.76 Hz put the two games at 60.9 and 59.4 fps. The race keeps every player's frames in step, so the slower game fell further behind each second until it left.
- **Fix:** while a co-op node is up, `vka_panel_tick` (`vka_present.c`, through `vkpanel_tick` in `vka_panel.h`) returns the period as given, so every player paces on the host's 60.000 Hz clock. The panel line says `fallback: local play`. A panel that is not exactly 60 or 120 Hz then shows a frame for one refresh more now and then (about once a second at 121.8 Hz).
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md), local play between an Odin 3 (host) and an Odin 2 Portal (station), 0.1.10 (2026-12-02).
- **Check:** `t_android_panel` (`engine/host/tests`); the panel line in each device's log shows `acquire pacer 16.667 ms a frame (fallback: local play)`.

### Local-play datagrams that would need IP fragments

- **Symptom:** Mario Kart 8 Deluxe's datagrams of up to 1,460 bytes (lobby and race set-up; 340 bytes in a race) go out as IP-fragmented UDP packets. On a path that drops fragments they never arrive while smaller ones do (seen on WSL's mirrored loopback: 1,488-byte UDP payloads lost, 1,200-byte ones delivered).
- **Cause:** the co-op module sent every game datagram over UDP once the station's endpoint was proven. Its 16-byte header (24 and a 16-byte tag in internet play) plus IPv4 and UDP make a 1,460-byte datagram 1,516 bytes, over a 1,500-byte link's MTU; a console's own local network carries it in one frame.
- **Fix:** a datagram whose UDP payload would exceed 1,200 bytes (`UDP_SAFE_MAX`, `coop_mpnet.c`) rides the TCP control link as `M_DGRAM`, which every build already reads; smaller ones stay on UDP. The same limit applies to the relay's UDP extension.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) 4.0.1, datagram sizes from local play between two Android devices (2026-11-29).
- **Check:** `t_peanuts_local` (`engine/host/tests`).

### A slow or idle device stalls or fills a local-play room

- **Symptom:** in a local-play room, a station on a Wi-Fi that stalls gets seconds of stale game datagrams in a burst and then leaves the room (the host's log: `station link <n> down`, after `node <n> left`). Or the host refuses every new station with `mp: a link from <address> closed at once: every slot is taken` while fewer than 8 players are in the room.
- **Cause:** a game datagram too big for one unfragmented UDP packet ([above](#local-play-datagrams-that-would-need-ip-fragments)) rides the station's TCP link, and that path never dropped anything: a link that stopped taking bytes queued every datagram, up to 4 MiB in the link's own buffer and megabytes more in the kernel's send buffer (1.8 MB measured on Linux), then was closed. Separately, the host's 16 link slots limited only links still waiting for their HELLO to 4 per address: a link that said HELLO and answered PINGs kept its slot without ever joining, so one device or app could hold all 16.
- **Fix:** `coop_mpnet.c`: once a link holds 64 KiB unsent (`DGRAM_TX_MAX`), game datagrams for it are dropped and counted with the rate drops, as UDP would drop them; control frames still queue up to the 4 MiB limit. `coop_plat.c` sets `TCP_NOTSENT_LOWAT` to 16 KiB on every link, so the kernel holds little more than four of the biggest datagram frames unsent (bytes in flight are not limited, unlike a small `SO_SNDBUF`). Every link that has not joined now counts toward the 4 per address, and with every slot taken an unjoined link from the address with the most unjoined links (the oldest of those) is closed for the new one, so a station scanning with its one link goes last; a joined station's link is never taken. At most 8 links are closed this way per poll (the sockets wait in `zap[]` until the poll's results are read); a 9th new link in the same poll is refused.
- **Found on:** a code audit (2026-12-19), reproduced over 127.0.0.1: a joined station that stopped reading made the host queue 4,193,137 bytes before closing it, and 16 links from one address held every slot past the 10 s link timeout. Not yet seen on a device.
- **Check:** `t_coop_links` (`engine/host/tests`, `make coop-links`; `make coop-fuzz SECS=60` fuzzes the host and station parsers).

<!-- offline NSD application environment query. -->
### NSD application server environment query aborts during startup

- **Symptom:** the SDK aborts with result `0xe8d` after attempts to open `nsd:a` and `nsd:u`.
- **Cause:** `nn::nsd::GetApplicationServerEnvironmentType()` expects an answer from NSD command 100. The SDK aborts if neither service can open.
- **Fix:** the hook in `hle_offline.c` returns the retail environment enum `Lp` (1), consistent with the existing retail identifier `lp1`. The query works offline.
- **Found on:** [Captain Tsubasa 2: World Fighters](../../games/01009720213B0000/README.md#found-on-this-game).

### Network requests stay on hold before they settle

- **Symptom:** the boot sits at a black loading screen for good, CPU nearly idle, every thread waiting, about 1 boot in 6 (3 in 4 with four Mac hosts at once); the title movie is never opened, and the save files are never probed.
- **Cause:** a race the host's instant offline answers lost. The game's boot state machine (`main+0x1f2f0e0`, state at `this+0xd4`, found by probing the save probe's call stack and dumping the state each tick) stayed in state 7, which polls the status word (+0x14) of the game's BCAT news runnable ("OlimarMemo") for 0, 4, 5, 6 or 7; it read 1. The runnable's constructor (`main+0x203f3b0`) clears the status, starts `FBCATThread` and only then stores 1; the thread's `Run` (`main+0x203f510`) stores 2, calls `nn::nifm::SubmitNetworkRequest`, sleeps while `IsNetworkRequestOnHold`, and stores 6 when `IsNetworkAvailable` is false. On a Switch the request stays on hold while the nifm service evaluates it, so the constructor's 1 always comes first; the host answered "not on hold" at once, and a thread that ran before the constructor's store finished at 6, which the 1 then overwrote.
- **Fix:** a submitted request is on hold for the first `IsNetworkRequestOnHold` after the submission and settled as unavailable at the next (`hle_net.c`). On Horizon each query is an IPC to the nifm service, which evaluates the request as it serves them, offline a rejection; Pikmin 4 sleeps 10 ms between its queries, so the constructor's store always comes first.
- **Note:** the first fix held the request for 50 ms of host time. A game that bounds its wait by the number of queries never saw that end: Hades' `NetworkPollThread` (`main+0x27aaa0`) yields between queries and cancels after 2,000 (2,000 IPCs on a Switch, 0.1 ms here), then submits again at once, which kept a host core busy (1.17 billion queries a minute; with [A wait at two yields is not progress](threads.md#a-wait-at-two-yields-is-not-progress), 216,000 yields and half the CPU). Its stamp, `now_ns() | 1`, also read as settled whenever the next query came within the same 42 ns tick of the Mac's clock: 30% of Hades' submissions, and 42% back to back.
- **Found on:** [Pikmin 4](../../games/0100B7C00933A000/README.md) (Unreal Engine 4.26.2); [Hades](../../games/0100535012974000/README.md) (the 50 ms hold).
- **Check:** 12 of 12 boots with four hosts at once reached the title, with both fixes; a host that answers at once hung 1 of 4 in the same test.
- **Note:** how it was found: the hung boots' logs diverged from good ones at the save probe (`DM_FS=1`), the thread dumps showed nothing but idle waits, and `DM_PROBE` on the state machine, then `peek` lines in a hung run's `DM_CTL` file, followed the pointers to the status word (a probe on the hot path slowed the boot enough to hide the race: 8 of 8 good).

### Socket `Poll` and `Select` with nothing to wait on

- **Symptom:** one thread at 100% CPU from boot, with one SVC in 99 s (`NexusRevolution Socket`, `main+0x92c7c4`, the game's network thread).
- **Cause:** it calls `nn::socket::Poll(fds, 0, 33)`: no descriptors and a 33 ms timeout, which on hardware is a 33 ms sleep. The host failed every socket call at once, so the thread spun 11,000 times a second (88,000 hits of a probe in 8 s).
- **Fix:** `Poll` and `Select` with nothing to wait on (no descriptors, or only negative ones, which POSIX ignores) now wait out their timeout and return 0, in every mangling the host takes over, including SDK 4's `Select(int, fd_set*, …, timeval*)`; an endless timeout returns 0 after 100 ms, since a thread inside a host hook pauses for IL2CPP's collector only once the hook returns (`hle_net.c`, `dm_guest_sleep_ns` in `hle_thread.c`).
- **Found on:** [DARK SOULS: REMASTERED](../../games/01004AB00A260000/README.md) (SDK 4.5.0; one boot). Guest CPU fell from 1,030 to 60 ms per second.

<!-- socket error numbers -->
### Socket error numbers are Linux's

- **Symptom:** Mario Kart 8 Deluxe's local play ends with error 2618-0006 right after its first datagram socket calls.
- **Cause:** Horizon's bsd service numbers its errors as Linux does, though its stack is FreeBSD's (libnx's `convert_errno.c`: "Nintendo actually used the Linux errno definitions for their FreeBSD build"; yuzu's sockets `Errno` and Ryujinx's `LinuxError` agree). The host used FreeBSD's: `EAGAIN` 35 (Linux's `EDEADLK`) and `ENETDOWN` 50 (Linux's `ENOCSI`), and the co-op module's virtual sockets passed the module's FreeBSD values on. Pia calls `RecvFrom` without waiting, reads `nn::socket::GetLastErrno` and waits again only on 4, 11, 12 and 16 (its table at `main+0xf8b160`, used from `main+0xb4a404`); 35 was a failure.
- **Fix:** with a co-op node (`DM_COOP`) the socket error code is Linux's in every path (`SK_ENETDOWN` 100 and `SK_EAGAIN` 11, `hle_net.c`, `hle_offline.c`); `dm_coop_ret` (`hle_coop.c`) maps the module's FreeBSD socket range 35..65 to Linux's, and a failed co-op socket call sets the game's C `errno` too, as the [eventfds](#eventfds-served-offline) do. Without a node every game keeps the numbers it had, `ENETDOWN` 50 and `EAGAIN` 35 (`SK_ENETDOWN_OFF`, `SK_EAGAIN_OFF`), until a separate change, tested for regressions, moves offline too. On Android a game that gets Peanuts Local's Play together starts with `DM_COOP=auto` from a plain Play (a ready start, `dev.peanuts.local.LocalGame`), so its node, and with it the Linux numbers, come at its first nn::ldn or socket call; `DM_COOP=off` in its lines keeps it offline as before.
- **Found on:** [Mario Kart 8 Deluxe](../../games/0100152000022000/README.md) 4.0.1, local play between two Android devices (2026-11-29).
- **Check:** `t_net_coop` and `t_net_eventfd` (`engine/host/tests`).

## Settings, languages and fonts

### Language codes

- **Symptom:** the first comparison in `nnMain` aborted in `sm`.
- **Fix:** hooked: `settings::LanguageCode::Make` and the reversed `operator==(LanguageCode, Language)`.
- **Found on:** [Super Mario 3D World + Bowser's Fury](../../games/010028600EBDA000/README.md) (SDK 10).

### A language tag such as fr-FR in DM_LANG gives the game's first language

- **Symptom:** with `DM_LANG=fr-FR` (or `de-DE`, `es-ES`, `ja-JP`) the game starts in another language, Japanese in Mario Kart World; `DM_LANG=fr` gives French.
- **Cause:** `GetDesiredLanguage` handed `DM_LANG` to the game as typed. The console's codes are the 18 of `nn::settings::Language` (`ja`, `en-US`, `fr`, `de`, …, `zh-Hans`, `zh-Hant`, `pt-BR`); a game compares the desired code with them and takes its first language when none matches. A BCP-47 tag, as a phone or a player writes it, is none of them.
- **Fix:** `dm_lang_code` (`hle_oe.c`) maps a tag to the console's code: the codes themselves in any case, the language subtag with its region or script (`fr-FR` → `fr`, `fr-CA` → `fr-CA`, `es-MX` → `es-419`, `pt-PT` → `pt`, `en-AU` → `en-GB`, `zh-TW` / `zh-Hant-HK` → `zh-Hant`, `zh-CN` → `zh-Hans`), `_` as `-`; any other tag is `en-US` with a `[RED]` line naming the codes. `GetRegionCode` takes the mapped code. The log says what a tag was mapped to (`language: DM_LANG=fr-FR is fr`). The Android launcher's Game settings › **Game language** passes the phone's language (mapped the same way, `GameLanguage.java`) or a picked one. Tests: `engine/host/tests/t_oe.c`, `packer/tests/test_android_gamelanguage.py`.
- **Found on:** [Mario Kart World](../../games/0400C3F00006E000/README.md#found-on-this-game) (a player's report, GitHub #44). Applies to every game.

### Chinese language aliases in settings comparisons

- **Symptom:** `DM_LANG=zh-Hans` or `zh-Hant` reaches the game unchanged, but its startup menu falls back to Japanese; the older `zh-CN` or `zh-TW` spelling selects Chinese.
- **Cause:** Odyssey 1.4.1's language selectors (`main+0x977b30`, `main+0x977d30`) compare the desired code through `settings::operator==(LanguageCode, Language)` with only the deprecated `Language::Chinese` (6) and `Taiwanese` (11) entries, never `SimplifiedChinese` (15) or `TraditionalChinese` (16); its control data lists Simplified and Traditional Chinese, which the NSP script spells `zh-Hans` and `zh-Hant` (it turns `zh-CN` and `zh-TW` into those too). The real operator compares bytes with `MakeLanguageCode`, so on the console the system must hand this game `zh-CN` / `zh-TW`; the host compared bytes the same way with `DM_LANG`'s spelling, so `zh-Hans` did not match `zh-CN` and `zh-Hant` did not match `zh-TW`.
- **Fix:** both settings equality hooks share an alias-aware comparison (`hle_sdk16.c`): Simplified Chinese's two spellings match each other, as do Traditional Chinese's. The scripts stay distinct; `GetDesiredLanguage`, `LanguageCode::Make` and the available language list keep their original codes and indices. No title-specific override. This stands in for the system's choice of spelling, whose rule per title is not known (open): a game that compares the code with its own strings, or looks up `zh-CN`'s index in the available list, still needs the exact spelling. A synthetic full matrix tests both operand orders, malformed codes and the unchanged list.
- **Found on:** [Super Mario Odyssey](../../games/0100000000010000/README.md) (1.4.1, SDK 7.3.2; fresh-save Mac startup menus in Simplified and Traditional Chinese after the comparison fix).

### Available language codes and their count

- **Symptom:** abort in `sm::Initialize` under `nn::settings::GetAvailableLanguageCodes` (early in `nnMain`, `main+0x327888`); abort in `sm::Initialize` under `nn::settings::GetAvailableLanguageCodeCount()` (`main+0x117590`).
- **Cause:** Paper Mario asks for up to 32 codes and takes the index of `oe::GetDesiredLanguage`'s code in the list as its language. Catherine compares `LanguageCode::Make(0 … count − 1)` with `GetDesiredLanguage`'s code.
- **Fix:** the host lists the system's codes in `nn::settings::Language` order, the table `LanguageCode::Make` uses, and reports the count of that table (`hle_sdk16.c`).
- **Found on:** [Paper Mario: The Thousand-Year Door](../../games/0100ECD018EBE000/README.md) (SDK 15.3.2, the codes), [Catherine: Full Body](../../games/0100BF00112C0000/README.md) (SDK 8.2.1, the count; one boot).

### Region code from the language

- **Fix:** `oe::GetRegionCode` answers from the language: Japan, the Americas, Europe or Hong Kong / Taiwan / Korea.
- **Found on:** [Animal Crossing: New Horizons](../../games/01006F8002326000/README.md) (SDK 20.5.4; found in `main`'s imports before the first boot).

### Shared font address: BFTTF header or bare TTF

- **Symptom:** the font engine runs on garbage; crash after the shared fonts load, looking up the "?" glyph (`main+0x6c73c0`, a font cache lookup returning null), with SDK 10's `ScalableFontEngine::LoadFont` failing with error 403 and `SetFont` with 301 on both stand-in fonts; or Japanese, Korean or Chinese text draws nothing in a Unity game while Latin text is fine (Patrick's Parabox's language menu showed three blank lines).
- **Cause:** consumers read the shared font differently.
  - The SDK's font engine calls `ScalableFontEngineHelper::Decode(ptr, size)`, which XOR-decodes in place unless the first word is the "already decoded" marker (LE `0x18029a7f`). So for a game that decodes it the system shared font must look like BFTTF: serve `marker + bswap(size ^ 0x49621806) + TTF` (`hle_sdk16.c`). Mario decodes the pointer and needs the 8-byte BFTTF header in front.
  - 3D World records shared fonts as type 0 (`main+0x975658`), calls no `ScalableFontEngineHelper::Decode` and hands the `GetSharedFontAddress` pointer straight to `LoadFont`, so the pointer must be the plain TTF. SDK 10 and older games all take the plain TTF.
  - Unity's Switch player hands the shared fonts straight to FreeType. In Patrick's Parabox (SDK 13) the game's one font (Jost, a Unity dynamic font) falls back to the OS fonts for those glyphs, and the player loads them from the shared fonts: `main+0x2390b0` maps the names `Switch_Font_STD`, `Switch_Font_CN_Simplified`, `Switch_Font_CN_Extended`, `Switch_Font_CN_Traditional`, `Switch_Font_KR` and `Switch_Font_NIN_Extended` to types 0–5 and hands `GetSharedFontAddress` / `GetSharedFontSize` straight to FreeType's `FT_New_Memory_Face` (`main+0x23b2e0`), as libnx homebrew does with the same pl offsets. The host gave every SDK 11+ game the 8-byte BFTTF header in front, so every face failed to open.
  - The SDK's `GetSharedFontAddress` is the shared memory base plus the pl service's offset, with no adjustment, and that offset points past the header (yuzu's pl service: "font offset and size do not account for the header"); Captain Toad (SDK 8) records its shared fonts as plain TTFs and calls `Decode` only for its BFTTF formats.
  - A game on a newer SDK can import `Decode` (and so get the header) yet hand the address straight to `LoadFont` the same way (The Legend of Zelda: Echoes of Wisdom 1.1.0, SDK 20.5.1: `main+0x8b37c` crashed at address 0x38).
- **Fix:** the host first decided by the SDK version alone (SDK 10 and older the TTF, SDK 11+ the header). Now the address is the header (marker form above) only for a game on SDK 11 or later whose `main` or an NRO imports `nn::fontll::ScalableFontEngineHelper::Decode` (Wonder, Breath of the Wild, Tears of the Kingdom, Pokémon Legends: Z-A); every other game gets the TTF itself (`font_skip` in `hle_sdk16.c`, `dm_game_imports` in `loader.c`; a profile key `shared_font` overrode it until no profile set it). The host's `LoadFont` takeover passes the TTF past the header whenever it is given the host's own BFTTF base, so the address form `font_skip` picks only matters to `Decode` and other readers (`hle_sdk16.c` `h_font_LoadFont`).
- **Check:** 3D World's case was found by probing the engine's error code after each call (`DM_PROBE` on the instruction after `GetError`).
- **Note:** of the games on hand, the ones that call `GetSharedFontAddress` without importing `Decode` are all Unity players (Engage, Ace Attorney Investigations Collection, Brain Memory Training Academy, Patrick's Parabox). To see which fonts a Unity game asks for, probe its name mapper's entry (`DM_PROBE=main:2390b0` on Patrick's Parabox 1.0.1; the function is the one `main` caller of `GetSharedFontLoadState`).
- **Found on:** [Super Mario 3D World + Bowser's Fury](../../games/010028600EBDA000/README.md) (SDK 10, the plain TTF); [Super Mario Bros. Wonder](../../games/010015100B514000/README.md), [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md), [The Legend of Zelda: Tears of the Kingdom](../../games/0100F2C0115B6000/README.md), [Pokémon Legends: Z-A](../../games/0100F43008C44000/README.md) (the `Decode` importers); [Patrick's Parabox](../../games/0100E44016C22000/README.md) (the blank CJK text, 1.0.1); [Captain Toad: Treasure Tracker](../../games/01009BF0072D4000/README.md) (SDK 8, plain TTFs); [Fire Emblem Engage](../../games/0100A6301214E000/README.md), [Ace Attorney Investigations Collection](../../games/010005501E68C000/README.md), [Brain Memory Training Academy](../../games/0100F5D01DA3A000/README.md) (the other Unity players); The Legend of Zelda: Echoes of Wisdom 1.1.0 (no profile).

### Shared fonts requested all at once

- **Symptom:** abort in `nn::sm::Initialize` under `nn::pl::sharedresource::GetPlatformSharedResourceManager` (first thing in `nnMain`).
- **Cause:** the game asks for every shared font at once with `pl::GetSharedFont(int *, SharedFontData *, int, LanguageCode)` (`sdk+0x40f270`), not by type. `SharedFontData` is 0x18 bytes {u32 type, address, size}; the SDK adds the pl service's offsets, which point past each font's 8-byte BFTTF header, to the shared memory base, and the game hands each address straight to `ScalableFontEngine::LoadFont` (`main+0x501ff0`).
- **Fix:** the hook returns the six types in order with the stand-in TTFs past the header, whatever `font_skip` says (`hle_sdk16.c`).
- **Found on:** [Rhythm Heaven Groove](../../games/0100D9F01D474000/README.md) (SDK 21.4.0, one boot).

### Shared font load request

- **Fix:** `pl::RequestSharedFontLoad` is hooked (an SDK 20 call that reaches a service).
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) (1.9.0, SDK 20.5.22).

### Nintendo-extension glyphs for button icons

- **Symptom:** controller-button icons in text show as `?`.
- **Cause:** those glyphs come from the system shared font's Nintendo-extension set (private-use code points; Mario's `GameMsg/Key.msbt` uses U+E0E0–E0F0 for A/B/X/Y/L/R/ZL/ZR/SL/SR/D-pad/+/−, U+E0AB–E0AE for D-pad directions, U+E090–E097 for stick arrows, U+E100/E101 for sticks).
- **Fix:** `packer/make_ext_font.py` generates a stand-in `nintendo_ext.ttf` with those icons; the host serves it for shared-font type 5 (`DM_FONT_DIR` or `DM_SHARED_FONT_EXT`) and a desktop font for the other types.
- **Note:** to find which code points a title uses, scan the `TXT2` sections of its MSBT files for U+E000–F8FF.
- **Found on:** [Super Mario Bros. Wonder](../../games/010015100B514000/README.md).

### Shared fonts on iOS

- **Symptom:** on a phone, `GetSharedFontLoadState` would report "not loaded".
- **Cause:** the macOS stand-in path (`/System/Library/Fonts/Supplemental/Arial Unicode.ttf`) does not exist on a phone.
- **Fix:** the iOS app ships `dm/font/standard.ttf` and `dm/font/nintendo_ext.ttf` (copied / generated by `build_ipa.sh`) and sets `DM_FONT_DIR`.
- **Found on:** every game on iOS (general).

## C library, time and random numbers

### Time zone rules, calendar conversion and the network clock

- **Fix:** hooked: `time::ToPosixTime` (host `mktime`), and `time::ToPosixTime` with an explicit rule (the host's zone, as for `ToCalendarTime`); `time::LoadTimeZoneRule` and the `ToCalendarTime` overload with a rule (the host's zone is used); `time::StandardNetworkSystemClock::IsAccuracySufficient` (offline: no). `time::GetDayOfWeek` is a pure computation and needs nothing.
- **Found on:** [13 Sentinels: Aegis Rim](../../games/01003FC01670C000/README.md) (SDK 11, `ToPosixTime`); [Monster Hunter Rise](../../games/0100B04011742000/README.md) (SDK 11, the rest); [Octopath Traveler 0](../../games/01005270232F2000/README.md) (`GetDayOfWeek`); [Pokémon Legends: Z-A](../../games/0100F43008C44000/README.md) (19.3.11, `ToPosixTime` with an explicit rule, found in the imports before it was met).

### Steady clock, clock snapshots and user clocks

- **Symptom:** SDK calls that reach the time service, each aborting in `sm::Initialize` (or found in the imports before they were met).
- **Fix:**
  - `time::StandardSteadyClock::GetCurrentTimePoint`: the host's real-time clock in seconds, fixed source ID (the monotonic clock until [The steady clock runs through sleep and restarts](#the-steady-clock-runs-through-sleep-and-restarts)); `GetSpanBetween` runs in `sdk` ([The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) 1.9.0, SDK 20.5.22). <!-- GitHub issue #329 -->
  - `time::ClockSnapshot::CreateWithStandardSystemClock` and `CreateWithAdjustableSystemClock`: 0xD0 bytes, filled on the host from the steady clock, the user clock and the calendar; the network fields stay 0. The type byte at `+0xcd` is 1 for standard and 2 for adjustable snapshots (0 means uninitialized), as verified in [Tears of the Kingdom's SDK](../../games/0100F2C0115B6000/README.md#services). The adjustable entry also dereferences the absent time-service session without a host take-over. `t_time` checks both registrations, guarded buffers, the adjustable calendar and location, and snapshot arithmetic. The adjustable crash and boot fix were reported for Tomodachi Life: Living the Dream in [PR #385](https://github.com/seedds/nxnative/pull/385); that gameplay report has not been repeated here.
  - The adjustable user clock (`time::AdjustableUserSystemClock::GetCurrentTime`, which the game's days follow) reads the time service's shared memory in the SDK (`MonotonicSystemClock::GetCurrentTime`, `sdk+0x4421cc`), which the host never maps, so it is the host's clock, as the user clock; `time::GetStandardSteadyClockCurrentTimePoint`, the free-function form of the steady clock ([Animal Crossing: New Horizons](../../games/01006F8002326000/README.md) SDK 20.5.4, found in `main`'s imports before the first boot).
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md), [The Legend of Zelda: Tears of the Kingdom](../../games/0100F2C0115B6000/README.md), [Animal Crossing: New Horizons](../../games/01006F8002326000/README.md).

<!-- GitHub issue #329 -->
### The steady clock runs through sleep and restarts

- **Symptom:** a game warns at start that the clock was changed and holds its time events, though nobody set a clock: after the phone slept or restarted between two runs, and at some starts even without that. Tomodachi Life: Living the Dream showed "Your system time has changed since the last time you played" and "If you start the game as is, the in-game time may change, or the items offered in shops may not change for a little while" at most starts; its fountain, the market in the afternoon and at night, and new foods stayed away for days. `time: the user clock was moved +N s between two snapshots` in the log names it.
- **Cause:** Horizon's steady clock counts from the RTC, so it runs on while the console sleeps and across restarts; its source ID changes only when the RTC is reset. The host's was the monotonic clock under one fixed source ID, and on Android `CLOCK_MONOTONIC` stops in deep sleep and starts again at 0 at every boot. The user clock context's offset (user time minus steady time) grew by each hour the phone slept, so `time::CalculateStandardUserSystemClockDifferenceByUser` between the snapshot a game saved and a new one reported the sleep as the user setting the clock forward; after a restart the steady clock went back and `CalculateSpanBetween` gave a negative span. The context was also worked out from two readings, one of each clock, so between two starts it could come out a second apart with no sleep at all. Tomodachi Life (1.0.4, `main+0x8713a8`, called from `main+0x86fd58` and `main+0x1f4a1e0`) compares the `ClockSnapshot` in its save with a new one. A span it cannot compute (status 2) or any user change (status 3, even −1 s on the AYN Thor) makes it show both messages and shift every timestamp it stores by the change, so the time does not count; a change of more than 2 hours forward, or back across a day, also sets a further flag (`main+0x1ce6614`, `main+0x1ce6f64`).
- **Fix:** one reading of the host's real-time clock gives both clocks (`hle_time.c` `user_clock`, `host_now`): the steady clock is that clock in seconds, the user clock the same reading plus the custom time's offset (`DM_TIME`, `DM_TIME_OFFSET`, which are fixed for the run). The context's offset stays the same through sleep and restarts and changes only with a custom time, which a game is meant to see as the user setting the clock. Changing the phone's own clock moves both, so a game counts it as time that passed. The source ID is new (`dmhost-steady-02`): a saved time point of the monotonic clock belongs to another clock, so the first start after the update has no span to it, as after an RTC reset (Tomodachi Life warns once). The real-time clock is read once a run, at the first call, and then advanced by `CLOCK_BOOTTIME` (`host_rt_ns`; Apple: `CLOCK_MONOTONIC`, which counts sleep there): `CLOCK_REALTIME` itself steps when Android corrects the phone's clock, backwards too, and a span within a run came out negative, which a Switch's steady clock never gives. So within a run both clocks only go forward and count sleep; a correction reaches the game at its next start, as time that passed (asked for in the review of PR #336). The C library's `CLOCK_MONOTONIC` stays the host's monotonic clock. The first eight snapshot comparisons with two steady clocks or a user change are logged. `t_peanuts_time` (`make GAME=<id> peanuts-time`, on Linux) runs sleep, restart, sleep during a run, a custom time, an old time point, clocks at other points within the second and the phone's clock corrected while a run goes on; against the old clock it fails 12 of its first 26 checks, and against the unanchored real-time clock 3 of its 31 (a span of −595 s for 5 s that passed).
- **Found on:** [Tomodachi Life: Living the Dream](../../games/010051F0207B2000/README.md) 1.0.4, GitHub issue #329 (a save started on Eden, played on a phone).

### Hooks whose return type did not match the SDK

- **Symptom:** a call the host answers reads as failed when it succeeded, or reads leftover register bits. Super Smash Bros. Ultimate refills the Spirit Board at every visit, since the elapsed time between two snapshots never reads as known.
- **Cause:** four take-overs declared another return type than the SDK's own function: `time::CalculateSpanBetween` returns bool (true when the span is stored), and the host returned a Result 0; `nifm::HandleNetworkRequestErrorResult` returns bool, and the host returned a Result whose low bit happened to be 0; `audio::AcquireAudioDeviceNotificationForOutput` and `pl::BeginVrMode` return a Result, and the host's were `void`. Checked in the `sdk` of SDK 12 to 20 (Metroid Dread `sdk+0x3ab540`, `+0x336210`, `+0x534a0`; Breath of the Wild `sdk+0x412970`).
- **Fix:** each returns what the SDK does: the span call 1 or 0; the network call 0 (not resolved, offline); the notification 0 the first time and 0x499 (already acquired) after; `BeginVrMode` 0xd08e, the SDK's own answer when `pctl::CheckStereoVisionPermission` refuses, which the host now does too, having no VR display (Breath of the Wild's options then stay 2D, as MacNativeGames found). `t_time` checks the span call's values.
- **Found on:** reported by MacNativeGames on [Super Smash Bros. Ultimate](../../games/01006A800016E000/README.md) (the Spirit Board) and Breath of the Wild 1.6.0 / 1.9.0 (the VR option); the Spirit Board was not replayed here.

### `clock_gettime(CLOCK_REALTIME)` through the time source pointer

- **Symptom:** `std::terminate` (`Break` from `sdk+0x5bfa48`) at the first real-time read (right after the first-boot dialog, `main+0x3f3f68` → `system_clock::now()`).
- **Cause:** `clock_gettime(CLOCK_REALTIME)` calls through a source pointer (`sdk+0xb05010`) that `nntimeStartup` sets once `time::Initialize` succeeds: 1 = `nn::time::GetStandardUserSystemClockCurrentTimespec`, 2 = the adjustable clock's (`sdk+0x8e414`). Both asked the time service.
- **Fix:** they are host take-overs now (`hle_time.c`), and `system_clock::now()` works on any build.
- **Found on:** [Ace Attorney Investigations Collection](../../games/010005501E68C000/README.md) (1.0.0.2, SDK 17.5.3).

### Guest clock reads wait while the app is in the background

- **Symptom:** after switching apps and back, one guest thread at 100% in a tight loop (`main+0x9abd0`, `x10 = 0`); the game freezes, picture still, sound on. Mac repro `DM_OE_SCRIPT=bg=1@20,bg=0@25`.
- **Cause:** the frame pacing measured a frame period of 0 (`main+0x5926a8`: the clock difference between two frames). The host freezes the guest clock in the background but its threads went on, so two frames read the same time.
- **Fix:** guest reads of the system counter (the `cntpct` gate, `svc GetSystemTick`) now wait while the app is in the background (`hle_os.c` `guest_clock_read_wait`); host work and the keyboard freeze ([The software keyboard blocks only its caller](#the-software-keyboard-blocks-only-its-caller)) keep the frozen clock.
- **Found on:** [Super Mario Galaxy 2](../../games/0100FD8022DAA000/README.md) (one of two causes; the other is [Focus handling mode decides whether focus changes are notified](#focus-handling-mode-decides-whether-focus-changes-are-notified)).

### Cryptographically random bytes

- **Symptom:** abort in `sm::Initialize` under `nn::crypto::GenerateCryptographicallyRandomBytes` (Unicorn Overlord: `std::random_device` → the `sdk`'s own `getentropy` → `InitializeCsrng`; Z-A: the first call in `nnMain`, `main+0x1734b4`).
- **Cause:** the bytes come from the csrng service. The `sdk` defines `getentropy`, so the host's `getentropy` hook never sees the call, but the call into `nn::crypto` goes through the `sdk`'s PLT.
- **Fix:** an `HLE_FORCE` on it fills from the host's entropy stream, the same stream as `getentropy` (`hle_os.c`).
- **Found on:** [Unicorn Overlord](../../games/010069401ADB8000/README.md) (SDK 16.2.4; one boot), [Pokémon Legends: Z-A](../../games/0100F43008C44000/README.md) (19.3.11; one boot).

### `clock_gettime` is `nn::time`'s steady clock (SDK 22)

- **Symptom:** `libc++abi: terminating due to uncaught exception of type std::__1::system_error` (the arguments came out as rubbish, the format named the failure) once the game's own code ran, with `sdk+0x5f2e60` (`std::terminate`) and `sdk+0x66ad2c`/`sdk+0x66acc8` (`get_terminate`/`terminate`) in the backtrace.
- **Cause:** SDK 22's exported `clock_gettime` (`sdk+0xa1430`) accepts `CLOCK_REALTIME` and `CLOCK_MONOTONIC` and returns `ENOTSUP` for ids 2–11; both accepted ids jump through musl ifunc slots in the SDK's data (`sdk+0xba5018`, `sdk+0xba5020`) whose `R_AARCH64_GLOB_DAT` relocations bind `nn::time::GetAdjustableUserSystemClockCurrentTimespec`, `_ZN2nn4time41GetStandardUserSystemClockCurrentTimespecEP8timespec` and **`_ZN2nn4time37GetStandardSteadyClockCurrentTimespecEP8timespec`** (`sdk+0xb92298`). The first two were answered from [the CLOCK_REALTIME entry](#clock_gettimeclock_realtime-through-the-time-source-pointer); the steady one was not, so the SDK's shared-memory client ran, could not read the time service's page, and returned an error, which `std::chrono::steady_clock::now()` (`sdk+0x5f2e10`: `mov w0,#1; bl clock_gettime; cbnz w0` → `std::__1::__throw_system_error`) turned into the exception.
- **Fix:** `hle_time.c` answers `GetStandardSteadyClockCurrentTimespec` with the host's monotonic clock (`struct timespec` from `clock_gettime(CLOCK_MONOTONIC)`). The network-clock variants (`_ZN2nn4time44GetStandardNetworkSystemClockCurrentTimespecEP8timespec`, `_ZN2nn4time46GetAdjustableNetworkSystemClockCurrentTimespecEP8timespec`) are left unbound: none of the games seen reaches them, and the network clock is not accurate from the host anyway. To name such a failure, `hle_sdk16.c` takes `nn::diag::detail::VAbortImpl` (an assert, an uncaught C++ exception or an SDK check with a message): it logs `[diag] abort at <function>: <expression> (<file>:<line>) message format <format>` and then aborts as `AbortImpl` does. Only the format is printed: the host cannot expand a `va_list` the guest built.
- **Check:** with `DM_AUDIO=1`, a run to the first room has no `[diag]` line and the frame counter keeps advancing.
- **Found on:** [Well Dweller](../../games/0100217023F6C000/README.md) (SDK 22.2.0), in `std::chrono::steady_clock::now()` called from GameMaker's frame-timing helper.

## Modules and symbols

### Host symbol indexes avoid repeated name scans

- **Symptom:** relocation repeatedly scans all HLE and forced-takeover entries, and named-stub reuse becomes quadratic as more imports are missing.
- **Cause:** module exports already had a name index, but `resolve_import`, `hle_implements`, `force_lookup` and stub reuse still searched their tables linearly.
- **Fix:** open-addressed name indexes store entry numbers. HLE duplicates retain the first entry; forced-takeover duplicates still abort. Stub insertion grows its index above half capacity and retains existing stub numbers. Resolution is serialized at startup and by the module write lock during runtime NRO loading; module string tables stay mapped across unload.
- **Found on:** [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md#found-on-this-game), reported in [PR #261](https://github.com/seedds/nxnative/pull/261).
- **Check:** `make -C engine/host/tests GAME=010015100B514000 symbols nro` covers collisions that wrap around the table, duplicate precedence/rejection, absent sections and names, counting-wrapper selection, all 4,096 stubs through growth and reuse at capacity, and NRO relocation/lifecycle. The symbol test also passes AddressSanitizer and UBSan. A local arm64 Mac synthetic 270-entry HLE table with 25% misses, Apple clang 21 at `-O1`, took 375–442 ns per linear lookup versus 15 ns indexed (25–29x; three runs of 360,000 lookups). This measures lookup cost, not overall game loading time; no new gameplay run here.

### Global symbol resolution in load order

- **Symptom:** a library's `free` rejects a pointer (`CentralHeap::Free` → `NotNMallocPtrError`).
- **Cause:** the game's `main` defines its own `operator new` / `delete` (Unity's memory manager) and `sdk` has a copy forwarding to `malloc` / `free`.
- **Fix:** symbols are resolved globally in load order (the first module's definition wins, also for a module's references to its own exports); only local / non-default-visibility symbols bind to the module itself (`loader.c`). The loader logs how many references bind to an earlier module.

### Undefined weak imports bind to 0

- **Symptom:** a weakly imported function the game calls although nothing defines it: an `UNIMPL` line, then an abort.
- **Cause:** the loader bound every undefined import to a named stub, so the address test the compiler emits for a weak symbol saw a function.
- **Fix:** an undefined weak symbol that no module defines and the host does not implement is now 0, as Horizon's rtld binds it (`loader.c`, logged as `undefined weak … bound to 0`).
- **Found on:** [Octopath Traveler 0](../../games/01005270232F2000/README.md) (the `thread_local` init function `_ZTHN13LowLevelTasks5FTask10ActiveTaskE`).

### `nn::ro` and its port

- **Symptom:** crash in `nn::ro::InitializeWithPortName`.
- **Cause:** `nn::ro` connects to `ldr:ro`.
- **Fix:** take over `Initialize` and answer `LookupSymbol` from the loaded modules (`hle_ro.c`). Check the mangled names against the new title's imports: SDK 19's `LoadModule` takes one more bool (`_ZN2nn2ro10LoadModuleEPNS0_6ModuleEPKvPvmib`), so the hook for the older form did not catch it and the SDK's own code would have run.
- **Found on:** [Hades II](../../games/0100A00019DE0000/README.md) (SDK 19's `LoadModule`).

### `ro::ProtectRelro` runs natively

- `nn::ro::ProtectRelro` (called from `main`'s DSO init), a new import of SDK 20, needs nothing: it runs natively on the host's no-op `SetMemoryPermission` / `SetMemoryAttribute`. Found on [The Legend of Zelda: Breath of the Wild](../../games/01007EF00011E000/README.md) (1.9.0, SDK 20.5.22).

### Loading NROs with `ro::LoadModule`

- **Symptom:** the frame loop runs, but the game waits for code it loads itself (`ro::RegisterModuleInfo` / `ro::GetBufferSize` red lines; `main` imports 1,045 `lua2cpp::create_agent_*` functions, global, that no ExeFS module defines, bound to stubs at start).
- **Cause:** the fighters' code is 98 NROs inside `data.arc`, registered by `.nrr/cross2_*.nrr`. The SDK's own `LoadModule` (SDK 8.2.1 `LoadModuleInternal`, `sdk+0x347460`) uses the service only to map the image, then zeroes bss, relocates through rtld's module lists, calls the module's init and binds the variables of the modules loaded before; the host replaces rtld, so it takes over the whole call.
- **Fix:** the NROs are collected at pack time by the SHA-256s the NRRs list (`packer/nro_collect.py`: loose files, the current files of an indexed archive, or a scan for stored and zstd-framed NROs; Smash's NRRs of older releases also register 666 superseded copies, which `data.arc` still holds and which are left out), rewritten like any module (`patch_nso.py` reads NROs: the flat image, segments at +0x20, build ID at +0x40) and listed in `<patched dir>/nro.tsv`. The host maps them all at start and keeps them out of symbol lookups; `LoadModule` finds one by the image's SHA-256, restores its data and bss (after the first load), relocates it against the modules loaded then in load order, binds the earlier modules' symbol relocations it defines (main's `lua2cpp` stubs), fills `nn::ro::Module` as the SDK does (+0 module, +8 state 1, +0x10 image, +0x18 buffer) and calls its `DT_INIT`; `UnloadModule` calls `DT_FINI` and binds every relocation that pointed into it again (`loader.c` "NRO modules", `hle_ro.c`). `GetBufferSize` returns the bss size from header +0x38 as the SDK does. The startup init pass must skip NROs (their init ran unrelocated and crashed). Only data is written at a load, so it works with code embedded in the iOS executable: `gen_embed.py` packs the NROs into three sections (`__dm_nro_x0`, `__DM_NRO_W`, `__dm_nro_x1`) and a table of their pieces (`__dm_nro_tab`), since a Mach-O file has at most 255 sections and three per NRO would pass it, and `map_image` maps an NRO from there (`loader.c` `nro_pieces`).
- **Found on:** [Super Smash Bros. Ultimate](../../games/01006A800016E000/README.md) (13.0.5): it loads six NROs in its first 30 s and calls none of the stubs. Played on an iPhone.

The collector also reads `.nrolz` containers, which Super Mario Sunshine 1.1.4 uses in Super Mario 3D All-Stars. A 32-bit big-endian size precedes a raw LZ4 block. The collector takes the decoded NRO only when its size agrees with the container and its SHA-256 matches the NRR registration.

### The JIT service (`nn::jit`)

- **Symptom:** a write fault about 0.4 s in, at `main+0x70f0c`, in a loop over a table that should list the game's generated code. The log shows the `jit::` calls but no code made. Super Mario 64 (`010049900F546001`) (3D All-Stars) on an AYN Odin 3.
- **Cause:** the game imports `nn::jit` (`main+0x28c0`). On Horizon the JIT service (jitsrv) loads the plugin NRO the game hands it, `EmuSystemJITPlugin.nro`, into its own process, and has it write code into a view of the game's memory that the game runs from. Mario 64 asks `GenerateCode` for commands 1 to 4: command 3 translates its N64 code into 14 MB of ARM64 at boot, and command 4 translates more as play reaches it. It does not check the results, so without a service its tables stay empty.
- **Fix:** the host is the service (`engine/host/hle_jit.c`). The plugin is one of the pack's NROs: the collector takes it through the game's NRR like any other ([Loading NROs with `ro::LoadModule`](#loading-nros-with-roloadmodule)), and the host finds it by the SHA-256 of the image the game passes. It is loaded in the game's process and called on the game's thread, with the host's `memcpy`, `memmove` and `memset` and the game's helper table (`Control` command 0). The code memory becomes a memfd mapped read-execute at the game's address, with a read-write view the plugin writes through, so no page is writable and executable at once. The plugin's interface was read from its disassembly and checked by running it under an emulator with the game's arguments: the comment at the top of `hle_jit.c` has it. The generated code uses no x18, `svc` or system register, so it runs as made; `jit_scan` logs any word that would need the rewriter (`[RED] jit: generated code at`).
- **Found on:** Super Mario 64 1.1.4 (3D All-Stars) on an AYN Odin 3, Turnip: it plays at 30 fps, the game's own rate. The log's `jit::GenerateCode` lines show what is made (the first four of each command, then powers of two).
- **Open:** one environment per process, as Mario 64 uses; only this plugin has been run. Linux and Android only: on Apple platforms `CreateJitEnvironment` fails with a red line (no memfd). No host unit test.

### NRO tables sized from the manifest and snapshots taken on demand

- **Symptom:** `FATAL .../nro.tsv: more NROs than module slots (MAX_MOD 128)` before `nnMain` (GitHub issue [#372](https://github.com/seedds/nxnative/issues/372)); after increasing the capacity, startup eagerly copies several GB of inactive NRO data and bss.
- **Cause:** the host used fixed 128-entry module and activation tables. It also allocated and copied every NRO's full writable image at startup so reload could restore it, including initially zero bss.
- **Fix:** count the manifest once before loading and allocate both tables at their final size, preserving every `module_t` address. Keep each NRO's initialized data only when it is first loaded, before relocation and initialization. Reload restores that data and zeroes bss; unused NROs need no snapshot. The original NRO header supplies the initialized data size.
- **Found on:** [FINAL FANTASY X/X-2 HD Remaster](../../games/0100BC300CB48000/README.md), 1,432 NROs plus three initial modules; 5,836 MB of writable data and bss versus 767 MB of initialized data across all NROs. Most effect modules stay inactive on a short route.
- **Check:** `make -C engine/host/tests GAME=01007BB017812000 nro` exercises manifest sizing, the last slot of a 1,435-slot table, load order, initialized-data restoration and zeroed bss after reload.

### Online SDKs in NROs are never loaded

- **Symptom:** `[EOS] Failed to create platform` (the game plays offline); `refused …: an online SDK (Epic Online Services), not loaded`; `refused an NRR that registers only online SDKs (1 hashes)`.
- **Cause:** Epic Online Services in an NRO (`rom:/nro/EOSSDK-Switch-Shipping.nro`, loaded with `ro::LoadModule`; `main` imports the `EOS_*` functions). Before the host loaded NROs, the imports stayed `UNIMPL` stubs and `EOS_Platform_Create` handed back a garbage handle; the game checks it and plays offline.
- **Fix:** the host now loads NROs ([Loading NROs with `ro::LoadModule`](#loading-nros-with-roloadmodule)), but never an online SDK, whatever the game: an NRO that exports `EOS_Platform_Create` is left out of the pack (`packer/nro_collect.py` `ONLINE_SDKS`, a `refused` row in `nro.tsv`) and `ro::LoadModule` refuses it with one log line (`refused …: an online SDK (Epic Online Services), not loaded`), also by the export when an older `nro.tsv` has it. An NRR that registers only such modules fails `RegisterModuleInfo`, as every registration did before the host loaded NROs, so the game takes the path it took then. So both games behave as before: offline, local saves.
- **Found on:** [Absolum](../../games/0100A83022A22000/README.md) (SDK 18.3.2, one boot each); [Hades](../../games/0100535012974000/README.md): it never asks for the module (checked on 1.0.38233: `refused an NRR that registers only online SDKs (1 hashes)`, no `LoadModule`, its frames as before). Hades' `main` imports only EOS Auth, Connect and PlayerDataStorage, Epic-account cross-save the host cannot serve; the real SDK would at best fail its login and at worst wait on time-outs or contact Epic's servers, with an unknown risk to the player's account.
- **Note:** open question for the maintainer: always load, refuse online SDKs (as now), or decide per profile.
- **Offline stand-in (on for every game whose modules include the SDK; `DM_EOS_STANDIN=0` refuses the SDK instead):** some games do not survive the refused load. Tetris Effect: Connected's Redpoint EOS plugin registers a delegate on the null object it gets with no platform, and FANTASY LIFE i asks for a platform handle and interfaces; each had a per-game cut. The stand-in of #2069 (null interfaces, behind `DM_EOS_STANDIN=1`) could not be the default: on a console with no network the interfaces exist and their calls fail through their completion delegates, so a game that waits on a login completion would wait for ever. Now the SDK is still never loaded, but `RegisterModuleInfo` and `LoadModule` succeed (the handle names the stand-in, `hle_ro.c`) and the game's `EOS_*` imports, named stubs since load time, answer as the SDK does offline (`hle_eos.c`, `eos_standin.h`, the SDK's own result values): `EOS_Initialize` succeeds once, then `EOS_AlreadyConfigured`; `EOS_Platform_Create` gives a platform (null before `EOS_Initialize` or without options) and `EOS_Platform_Release` frees it and drops its queued completions (`EOS_Shutdown` drops them all); every `EOS_Platform_Get*Interface` gives a handle of its own; an async call (`Handle, Options, ClientData, CompletionDelegate`) queues its completion, and the next `EOS_Platform_Tick` of the platform the handle belongs to calls the delegate once with `EOS_NoConnection` (`EOS_Success` for a `DeleteCache`, `EOS_InvalidParameters` for a null handle or options), the caller's `ClientData` (at +16 for the Mods calls and `DeleteSnapshot`, whose infos put a user ID first) and every other field zero; a sync getter gives no one logged in (count 0, null IDs, `EOS_LS_NotLoggedIn`); a `Copy*` or result-returning `Get*` gives `EOS_NotFound` and clears its output; a send gives `EOS_NoConnection`; a local setter succeeds; a `Create*` of a search or modification gives a handle its `Release` frees; an `AddNotify*` gives a notification ID and nothing notifies; `EOS_Platform_CheckForLauncherAndRestart` gives `EOS_NoChange` (its `EOS_Success`, which the stub gave, tells a game to quit for a restart). `eos_exports.h` has a row for each of the 684 functions the SDK NRO exports (Hades II's copy, SDK 1.17), by the family of its C signature; the 53 with no public declaration (internal Audio, BroadcastAudio, Mercury, RTCVideo and Switch-only calls) return 0, as the stub did, and a name of another SDK version is answered by its pattern. `LookupModuleSymbol` on the stand-in's handle gives the same stubs for the SDK's exports and fails for any other name, an `EOS_*` one too, as on Horizon; a stub made for a looked-up name keeps its own copy of the name, since the game reuses its buffer. The SDK is known by a refused row that names it (`(Epic Online Services SDK)`) or an NRO that exports `EOS_Platform_Create`; a refused row of another SDK does not turn the stand-in on. One log line names each stood-in call and its answer the first time (`EOS stand-in: EOS_Platform_GetAuthInterface → 0x…, an interface handle, offline`), and the first completions a Tick calls are logged. This moves Hades, Hades II, Double Dragon Revive and Absolum off the refused-load path: Hades' `main` now gets a platform, its `EOS_Auth_Login` completes with `EOS_NoConnection` and its `PlayerDataStorage` calls fail the same way. Checked by `engine/host/tests/t_eos_standin.c` (every export's answer; every async family completed once, on the next Tick only; handles; Release; a start that waits on its login completion) `t_nro.c` (the load, lookups and unload), `t_peanuts_eoswire.c` (the host's wiring on Linux: the stub asks at the call, `DM_EOS_STANDIN=0` and `=1`, a reused name buffer, an unknown name) and `t_peanuts_nroarena.c` (the detection from `nro.tsv`); phone runs of Hades and Hades II are pending.

### The game's code packed into `main` by a boot stub

- **Symptom:** `ro::LoadModule` of an NRO that no RomFS file holds: `[RED] … not in the patched modules' nro.tsv`, and `nro_collect.py` reports the registered hash not found (before it read version 1 NRRs: `no NRR file with hashes`).
- **Cause:** [Mario Tennis Fever](../../games/0400D4201C6EA000/README.md)'s `main` is a boot stub. Six threads each decode one part of the game's code, a 24.7 MB NRO, out of `main`'s data segment. Each part is a stream read backwards, every byte unscrambled against the byte read before it and a key that grows per byte (the last part also against an MT19937 stream), then Camelot's LZ (the CRA archive's). The stub registers the RomFS's NRR and loads the result with `nn::ro`. That NRR is version 1 (byte +5): its header is 0x180 longer, so the hash table's offset and count are at +0x4c0, not +0x340.
- **Fix:** `packer/boot_nro.py` decodes the parts offline, for the builds it lists (`BUILDS`, by `main`'s build ID: the table of stream ends is a fixed address). `nro_collect.py` reads the modules of the ExeFS beside the RomFS (a dump's `exefs`, an extraction's `ExeFS`, a `.nup` package's) and keeps a decoded NRO, like any other, only when an NRR registers its SHA-256; it reads version 1 NRRs as `hle_ro.c` does. No run of the game is needed (nxnative's Mac host captures the NRO from a run of the game instead; that capture is not ported).
- **Android pack:** `scripts/pack_android.py` collects the NROs this way into `<title ID>-work/android-nro/`, rewrites them with the modules and lists them in the pack's `nro.tsv` ([Pack a game](../../app/README.md#pack-a-game)); its shader split gets that folder as `DM_NRO_DIR`. The phone's Prepare collects them too.
- **Check:** `packer/tests/test_boot_nro.py` (synthetic streams made by the inverse of the format, both NRR versions, a boot-stub NRO beside a RomFS). On 1.1.1 `nro_collect.py` finds the NRO in 3.5 s, from the extraction and from the `.nup` package: the SHA-256 the NRR registers, the same bytes nxnative captured.
- **Found on:** [Mario Tennis Fever](../../games/0400D4201C6EA000/README.md) (1.1.1).

### GPU driver modules that are never loaded

- **Symptom:** `main` imports EGL (SDL3's GL support) and `vkGetInstanceProcAddr` (its Vulkan support), but the game renders with NVN (`FNA3D_Driver_NVN.cpp`).
- **Cause:** NVIDIA's OpenGL and Vulkan drivers (`subsdk1`, `subsdk0`) program the GPU through NvRm, which the host does not have.
- **Fix:** they are never loaded (`profile_guess.py` `GPU_DRIVERS`); the EGL imports stay unbound stubs that nothing calls.
- **Found on:** [Absolum](../../games/0100A83022A22000/README.md) (FNA3D).

### Modules only the NROs import from

- **Symptom:** `UNIMPL _ZN5movie12SetAllocatorEPFPvmmS0_EPFvS0_S0_EPFS0_S0_mS0_ES0_`, `UNIMPL glslcInitialize`, then `UNIMPL _ZN5movie9ExtractorC1ENS_13ContainerTypeE` and a crash reading address 0x18 in an NRO (`pc=nro18+0x97f4`) as the first movie starts.
- **Cause:** the provisional profile loads a subsdk only when `main` imports something from it that the host does not supply. The survey extracts only the code modules, so the NROs in the RomFS were not looked at. Portal's `main` is a launcher with SDL; its Source engine NROs play the movies through NintendoSDK_movie (`subsdk2`, imported by `video_nx.nro`) and initialize and call GLSLC (`subsdk0`, imported by `materialsystem.nro` and `video_nx.nro`). Left out, their imports were bound to stubs, and the stub constructor of `movie::Extractor` left the object empty.
- **Fix:** once the rewrite stage has collected the NROs, the NSP script adds to a provisional profile every subsdk whose exports an NRO imports and that no loaded module, other NRO or host hook supplies (`profile_guess.py` `nro_modules`, written under a section `After the NRO collection`). NVIDIA's GPU drivers stay out, as above.
- **Found on:** [Portal](../../games/01007BB017812000/README.md) (`modules main subsdk0 subsdk2 sdk`; `subsdk1`, NVIDIA's OpenGL driver, stays out).

### `ro::LookupModuleSymbol` for a name the module does not define

- **Symptom:** `[RED] ro::LookupModuleSymbol BuiltDebug: not defined in that module` once at boot; nothing goes wrong after it.
- **Cause:** the Source engine asks each module it loads for `BuiltDebug`, which only its debug builds define. `ldr:ro` fails such a lookup on Horizon too, and the game takes the failure as "release build".
- **Fix:** the host's answer was already Horizon's (a failure result). The line is no longer red when the module is a loaded one; a lookup in a module the host does not know stays red (`hle_ro.c`).
- **Found on:** [Portal](../../games/01007BB017812000/README.md).

### IL2CPP common string table intact

- Not needed in the end: the tolerant common string table of pull request #15. [Ace Attorney Investigations Collection](../../games/010005501E68C000/README.md) 1.0.0.2's `main` has the table intact at `main+0x46169ac`, 109 entries ending at `Hash128`.

### Code inherited from another title at fixed addresses

- **Symptom:** harmless on the build it was written for, silent memory corruption on any other.
- **Cause:** code that calls fixed module addresses. d2r-mobile's 3D render scale read a renderer pointer at `main+0x31e0848` and called `main+0x8582f0`; in Mario v0 that is the middle of a static initializer and only did nothing because the pointer happened to read 0.
- **Fix:** such code checks `module_t.build_id` now (written into `fixups.tsv` by the rewriter) and stays off on other builds.
- **Found on:** [Super Mario Bros. Wonder](../../games/010015100B514000/README.md) (v0, code inherited from d2r-mobile).

### Built-in fonts and the audio device notification of SDK 21

- **Symptom:** an abort connecting to `pl:u` at boot; a failed `nn::audio` call at boot.
- **Cause:** SDK 21 has new names: `nn::pl::GetBuiltInFontData` (a Switch 1 and a Switch 2 overload, each filling type, address and size, and returning whether the font is loaded) and `nn::audio::AcquireAudioOutputDeviceNotification`. Unhooked, they reach the services the host does not have.
- **Fix:** both hooked (`hle_sdk16.c`, `hle_audren.c`), with the same stand-in fonts and the same never-signaled event as their older names. The batch form `nn::pl::GetBuiltInFontDataSet` (Switch 2 types: count, entries, an array of type bytes and their number, at most 6) is hooked too: one entry per font in the order asked, with the same fill, and whether any is loaded. Unhooked, it aborts with result 0xe15 at `sdk+0x4fd4a4` after the `[RED]` line about `pl:u`. `GetBuiltInFontData` gives the plain TTF, past the 8-byte BFTTF header, as `GetSharedFont` does: the service's offsets point past the header, whatever `font_skip()` (the older `GetSharedFontAddress` convention) decides for the game's main. It first followed `font_skip()`, which gives a main that imports `ScalableFontEngineHelper::Decode` the header (nxnative PR #1639 made the change for the Switch 2 Edition of Super Mario Bros. Wonder). Of the programs on hand (2026-11-14, a scan of the packs' main and sdk images) two mains call it, both importing `Decode`: that program and Splatoon Raiders; Kirby and the Forgotten Land's Switch 2 Edition takes its fonts through `GetBuiltInFontDataSet`, whose only shared-font text is its Yes/No system window (`Builtin_S.bfcpx`); that window with the TTF is not yet checked on the phone (open). Donkey Kong Bananza, Mario Kart World, Kirby and the Forgotten Land, and Super Mario Bros. Wonder's program 0 read their fonts through `GetSharedFontAddress`, which this does not change. Breath of the Wild and Tears of the Kingdom are not on hand: whether their mains call `GetBuiltInFontData` is not checked.
- **Found on:** [Splatoon Raiders](../../games/0400380020056000/README.md) (upstream nxnative, c8521eeb); [Super Mario Bros. Wonder - Nintendo Switch 2 Edition](../../games/040015100B514001/README.md) (the TTF past the header); [Kirby and the Forgotten Land - Nintendo Switch 2 Edition](../../games/04004D300C5AE001/README.md) (SDK 19.3.7: `GetBuiltInFontDataSet`, from `main+0x65b534`, which retries every 100 ms until the fonts are loaded).

### No stand-in shared font on Android

- **Symptom:** (Android) `[RED] cannot open the standard shared font` at boot, then a crash in the game's font code (Splatoon Raiders: `CRASH sig=11 addr=0x66637300000100 pc=main+0x8109d8`).
- **Cause:** the standard shared font falls back to the system's own font when neither `DM_SHARED_FONT` nor `DM_FONT_DIR/standard.ttf` is set, and that fallback was macOS's Arial Unicode only. On the phone nothing opened, so SDK 21's `GetBuiltInFontData` filled no record, and the game, which on the console always has its fonts, used the record anyway.
- **Fix:** `hle_sdk16.c` `SYSTEM_FONT`: Android's `/system/fonts/Roboto-Regular.ttf`, which every Android has (Latin, Greek, Cyrillic). The CJK fonts there are `.ttc` collections, not one TTF, so Chinese and Korean system text has no glyphs yet (open). The Nintendo extension font (`nintendo_ext.ttf`, button icons) was missing on the phone, so those icons drew as `?`: resolved, [Button icons drawn as "?" on Android](#button-icons-drawn-as--on-android).
- **Found on:** [Splatoon Raiders](../../games/0400380020056000/README.md) on the phone (Turnip): boots past the font with it, as with `DM_SHARED_FONT=/system/fonts/Roboto-Regular.ttf`.
- **Check:** `make -C engine/host/tests GAME=<id> build/t_shared_font && engine/host/tests/build/t_shared_font`.

### Button icons drawn as "?" on Android

- **Symptom:** (Android) button icons in game text show as `?` ("Press ? + ? to start" on Super Mario Bros. Wonder's title screen); the log has `[YELLOW] Nintendo extended shared font missing (packer/make_ext_font.py generates nintendo_ext.ttf)`.
- **Cause:** the icons are glyphs of shared-font type 5, the Nintendo extension, at private-use code points (U+E0E0 = A button). The host serves `make_ext_font.py`'s stand-in for it (`DM_SHARED_FONT_EXT`, or `DM_FONT_DIR/nintendo_ext.ttf`), which the iOS and Mac apps ship; the APK had none, and the script's letters came from a macOS font only.
- **Fix:** the APK build makes it (`app/build.gradle` `nxExtFont`: `make_ext_font.py` into the assets, no font file in the sources; it needs fontTools, now in `packer/environment.yml`, and is tried again at the next build when it could not be made), `GameActivity` places it with `GameFonts` as `nintendo_ext.ttf` in the same `DM_FONT_DIR` folder as the bundled `standard.ttf`. Its letters come from that bundled Noto Sans (`third_party/fonts`, SIL OFL), which the build passes to `make_ext_font.py`, so the APK ships no system font's glyphs; it is also the script's default when macOS's Arial Rounded Bold is not there (`LETTER_FONTS`).
- **Found on:** [Super Mario Bros. Wonder](../../games/010015100B514000/README.md) on the AYN Thor (2026-11-13).

### The system window's text missing with Android's variable Roboto

- **Symptom:** (Android) text in one kind of window does not show while the rest of the game's text does: Splatoon Raiders' Yes / No window. The log has `shared font (standard.ttf): /system/fonts/Roboto-Regular.ttf`.
- **Cause (probable):** the window's layout (`Layout/Cmn_SystemWindow_00`) sets its text in `Builtin_S.bfcpx`, whose only font is `nintendo_udsg-r_std_003.bfttf`: the standard shared font, which the host serves from a stand-in. The game's other text uses its own fonts (`Font/*.bfarc`: `SpMain`, `SpTreasureBold`, ...). Since Android 12 `/system/fonts/Roboto-Regular.ttf` is a variable font (`fvar`, `gvar`, `avar`, `HVAR`, `STAT`; no `kern`), the only shared font in use that is one, and nn::fontll may not draw it. Not yet confirmed: no log of the window with a static font.
- **Fix (resolved 2026-11-08):** `SYSTEM_FONT` on Android is a list, `/system/fonts/RobotoStatic-Regular.ttf` (static, Android 13 and later; 305 KB on the Honor's Android 17) before `Roboto-Regular.ttf`; `font_first` takes the first that opens and says in its log line when the font is variable. `h_font_LoadFont` logs once `[RED] shared font: ScalableFontEngine::LoadFont(<name>) of the host's stand-in returned <code>` when the engine refuses the stand-in. `DM_SHARED_FONT=/system/fonts/Roboto-Regular.ttf` gives the old font back for a comparison. On the phone (the v0.2.0 release candidate, shader library `v-0035e16073bf`) the Yes / No text shows correctly; no log was read to confirm that RobotoStatic was the font opened, and the old font was not tried again, so the cause stays probable.
- **Found on:** [Splatoon Raiders](../../games/0400380020056000/README.md#found-on-this-game) (reported by the user on the Honor, Android 17).
- **Check:** `t_shared_font` (the list, the first font that opens, the `fvar` test).

### Shared fonts depend on the phone's fonts (one Roboto for six types)

- **Symptom:** (Android) text drawn through the shared fonts is missing or only partly there: Chinese, Japanese-in-Chinese-type and Korean strings show nothing but their Latin letters, button icons (U+E0E0...) show the notdef box, and what is drawn differs from phone to phone. [#223](https://git.eden-emu.dev/moceure/BananaNative/issues/223) (Splatoon Raiders and Star Fox, text missing or garbage; no log, so the font as the cause is probable, not confirmed).
- **Cause:** the earlier stand-ins ("No stand-in shared font on Android", "The system window's text missing with Android's variable Roboto") served the phone's own `/system/fonts/RobotoStatic-Regular.ttf` or `Roboto-Regular.ttf` for all six types. Roboto has Latin, Greek and Cyrillic only, so types 1-4 (Chinese, Korean) had no glyphs; type 5 (the Nintendo extension, button icons) had no icon font and used the same Roboto; and the file depends on the ROM (static or variable, present or not).
- **Fix:** the APK carries Noto Sans Regular (SIL OFL 1.1, subset to Latin, Greek, Cyrillic and common symbols, 337,344 bytes, `third_party/fonts`); the launcher copies it to `<files>/fonts/standard.ttf` and sets `DM_FONT_DIR` (`GameFonts.java`; a `DM_FONT_DIR` line of the player's wins). The host (`hle_sdk16.c` `font_resolve`) picks per type: 0: `DM_SHARED_FONT`, `$DM_FONT_DIR/standard.ttf`, the system's Roboto last. 1-4: `DM_SHARED_FONT` if set, else `$DM_FONT_DIR/cjk_sc.ttf` (1, 2), `cjk_tc.ttf` (3), `cjk_kr.ttf` (4), else a phone font that is a plain TrueType file (`NotoSansSC-Regular.ttf`, `DroidSansFallback.ttf`, ...), else the standard font. 5: `DM_SHARED_FONT_EXT`, `$DM_FONT_DIR/nintendo_ext.ttf`, else the standard font (the icons stay the notdef box; a self-drawn icon font is a follow-up). Every candidate except the `DM_SHARED_FONT*` switches must pass `font_unusable`: an sfnt header, not `ttcf` (a collection) and not `OTTO` (CFF outlines), and `head`, `cmap`, `glyf`, `loca`, `maxp` inside the file. A `.ttc` is deliberately not unpacked: Android's stock CJK collection holds CFF faces, which the check rejects anyway, and the SDK's font engine is not known to take CFF. One log line per type: `shared font type <n> (<name>): <file>, <bytes> bytes`; `[RED]` only when no standard font is usable. CJK glyphs themselves still need a `cjk_*.ttf` (a download is a design note only: `internal/2026-11-13-issue-triage/font-cjk-download.md`).
- **Found on:** [Splatoon Raiders](../../games/0400380020056000/README.md#found-on-this-game) and [Star Fox](../../games/0400E88025B1A000/README.md#found-on-this-game) (issue #223); every game that reads the shared fonts. Phone check open.
- **Check:** `t_shared_font` (the order per type, the BFTTF header and sizes, `font_unusable`), `test_android_gamefonts.py`.

### The Joy-Con mouse pointer

- **Symptom:** `[RED] sf: the game connects to service hid itself, which the host does not serve`, then `game called nn::diag abort: Result 0xe15` in `sdk`, at boot of a Switch 2 game that sets up the Joy-Con's mouse mode.
- **Cause:** `InitializeJcms` and `InitializeNmouse` open the hid service themselves, and the host has neither the service nor the sensor.
- **Fix:** the Jcms and Nmouse calls are hooked (`hle_hid.c`): no handles, a merged handle with no states, and the pointer's settings (`SetNmousePointerRanges`, `EnableNmousePointer`, `SetNmousePointerPosition`) with nothing to set. From upstream nxnative (0a759de7, 03d92a9f), with the pointer settings added here.
- **Found on:** [Mario Kart World](../../games/0400C3F00006E000/README.md) 1.8.0, on the phone, right after its graphics system came up; upstream: Fire Emblem Fortune's Weave, Pokémon Pokopia.

### GameShare guest displays

- **Symptom:** a crash at boot in `nn::vi` under `nn::streamplay::CreateIndividualDisplays`.
- **Cause:** a game can create its guest displays at boot, before any session, and the call starts a second display service the host does not have.
- **Fix:** `CreateIndividualDisplays`, `DestroyIndividualDisplays` and `GetNativeWindowHandle` answer that there is no guest (`hle_misc.c`; upstream seedds/nxnative 03d92a9f).
- **Found on:** [Pokémon Pokopia](../../games/0400A3A01EE4C000/README.md).

### GameChat at boot

- **Symptom:** `[RED] sf: the game connects to service chat:u itself, which the host does not serve`, then `game called nn::diag abort: Result 0xe15` under `nn::chat::Initialize`; with `Initialize` taken over, a null read or an abort in another `nn::chat` call (`sdk+0x6bc148`, `sdk+0x6bf2c8`).
- **Cause:** a Switch 2 game can initialize GameChat at boot. The SDK's `Initialize` opens `chat:u`, and its other calls go through the service object that `Initialize` makes.
- **Fix:** `nn::chat::Initialize` (ready, no chat), `IsChatting` (no) and `SetScreenSharingMode` (nobody to share with) are hooked (`hle_misc.c`), and `AttachToRoomInfoChangedEvent` (bound, never signalled), `SetSharingKey` and `ClearSharingKey` (nothing to share). Another GameChat call a game imports needs a hook of its own: unhooked, it reads the service object `Initialize` would have made (Mario Kart World 1.8.0: a null read at `sdk+0x6bc148` in `AttachToRoomInfoChangedEvent`). Every GameChat call Mario Kart World 1.8.0 imports is hooked now, as one state: no room (`GetRoomInfo`: no members), applets that close at once, and no camera. Its camera storage is set up at boot whatever the chat state, and each picture becomes a texture (an `nn::gs::NativeImageHandle` through `nvnNativeImage`; it aborts if one fails); the SDK's own `CalculateLocalCameraVideoBufferSize` aborted first (`sdk+0x6bf2c8`), because the taken-over `Initialize` never counts GameChat initialized. The host sizes the storage for its own layout (linear RGBA8, 256-byte rows, each picture 4 KiB aligned), keeps the pictures black in the game's buffer, makes the textures over them (`dm_chat_camera_image`, read by the native images of `nvn_texture.c`, from upstream's Fire Emblem Fortune's Weave work), and answers `RequestNext*CameraImage` with a sync handle that never signals (`DM_SYNC_NEVER`, which `nn::gs::TryWaitNativeSync` reads as not reached): no picture ever comes, so nothing shows.
- **Found on:** Hyrule Warriors: Age of Imprisonment (upstream nxnative, d70ee900; its profile is not on this branch); [Mario Kart World](../../games/0400C3F00006E000/README.md) 1.8.0 on the phone.

### GameChat queries from the title screen (SDK 21)

- **Symptom:** `CRASH sig=11 addr=0 pc=sdk+0x6be4d4` in `nn::chat::GetChattingUid()`, from the game's title screen code.
- **Cause:** SDK 21 games ask the chat library who is chatting, for the room, the sharing key, the virtual camera, the members' audio levels and the camera streams; the SDK's versions read the service object `Initialize` would have made.
- **Fix:** hooked as "no chat" (`hle_misc.c`): a zero Uid, `GetRoomInfo` fails (with `RES_FAIL`, the chat library's real result not being known), the sharing and virtual camera calls succeed and keep nothing, the camera streaming calls succeed and stream nothing, the next-image requests fail, no audio levels.
- **Found on:** [Star Fox](../../games/0400E88025B1A000/README.md): 33 `nn::chat` imports.

### The camera library's context and the graphics system check

- **Symptom:** at boot, `game called nn::diag abort` at `sdk+0x46e8b8` in `nn::gs::sdk::CheckGraphicsSystemInitialized`; with that answered, an abort on Result `0x30af3` from `nn::camera::sdk::CreateCameraContext`.
- **Cause:** a Switch 2 game can link the camera library into its own `main` and initialize it at boot whether or not a camera is there. `nn::camera::Initialize` first checks the sdk's graphics-system flag, which only `BootGraphicsSystem` sets, inside the driver's `nv::InitializeGraphics` that the host takes over. It then asks the sdk for a context, a session through the graphics server's user session, which the host does not have.
- **Fix:** `CheckGraphicsSystemInitialized` is answered from the host's record of `nv::InitializeGraphics` (`engine/gfx/hle_nv.c`). `CreateCameraContext` hands out a host session (`hle_misc.c`, `dm_sf_host_session` in `hle_sf.c`) on which every request succeeds with zeroed output. This is a stub, not a camera: zeroed answers read as no camera (command 3 "Default" gives context 0). Open: the context is closed through `svcCloseHandle`, which ignores host session handles, so its slot stays taken (one context per boot so far).
- **Found on:** [Mario Kart World](../../games/0400C3F00006E000/README.md) 1.8.0 on the phone (`nn::camera::Initialize` at `main+0xcdebc0`).

### The camera commands of SDK 21's own camera module

- **Symptom:** with the camera session answering 0xdc4 to every command, Star Fox logs `This platform does not support the camera function.` (its `vwebcam.switch2.cpp:997`) and dereferences a null on the way out (`main+0xba54e4c`); with 0x7c4 to every command its module aborts in `Initialize` (subsdk3+0x1ef4) or `Finalize` (subsdk3+0x200c).
- **Cause:** the game ships its own camera module (`subsdk3`, `nn::camera`) and sorts the results itself. `Initialize` sends command 3 with the device name `Default` and takes success or 0xdc4, the latter passed to the game as "no camera support", a path a console with a camera port never takes; `QueryDeviceConnection` (command 29, a DeviceRequest) reads 0x7c4 as `No camera device detected.`; `Finalize` sends command 4 and aborts on any failure; the connection event is command 21.
- **Fix:** `camera_answer` (`hle_sf.c`) answers commands 3 and 4 with success, 21 with an event that never fires, and the others, 29 among them, with 0x7c4, so the game sees a console whose camera port has nothing plugged in. `nn::applet::BeginUsingCameraResource` / `EndUsingCameraResource` (the module takes the applet's camera resource) and `nn::camera::sdk::DestroyCameraContext` succeed too; the SDK's versions read service objects the host never made. The client also ends the session with an HIPC Close (message type 2), answered with the closed-session result 0xf601 (`hle_sf.c`); before that it logged `[RED] sf: camera: HIPC message type 2 not served`. Mario Kart World 1.8.0, whose reading of 0xdc4 the old answer followed, is not re-tested here.
- **Found on:** [Star Fox](../../games/0400E88025B1A000/README.md).

### Whether the language selection is limited

- **Symptom:** a null read at boot in `nn::oe::IsLanguageSelectionLimited`, right after the game asks for its language.
- **Cause:** the SDK asks the `am` session at vtable +0x238, and the host never opens that session (`oe::Initialize` is taken over).
- **Fix:** hooked: no limit; the host's language is `DM_LANG` alone (`hle_oe.c`).
- **Found on:** Hyrule Warriors: Age of Imprisonment (upstream nxnative, d70ee900; its profile is not on this branch).

### The target frame rate (graphics frame length)

- **Symptom:** a null read at boot in `nn::os::SdkMutexType` under `nn::gs::sdk::SetGraphicsFrameLengthMode`, called from `nn::oe::SetGraphicsTargetFrameRate`.
- **Cause:** `SetGraphicsTargetFrameRate` maps up to 59 fps to mode 1, up to 119 to mode 2 and above to mode 3 (`SetGraphicsTargetFrameRateAuto` to mode 0) and calls `SetGraphicsFrameLengthMode`, which locks the gs graphics server's context and sends it the mode. The host has no graphics server, so the context is null.
- **Fix:** `SetGraphicsFrameLengthMode` is hooked and logs the mode once per change; both `oe` paths reach it. The host paces by the window's present interval (`hle_oe.c`).
- **Found on:** Hyrule Warriors: Age of Imprisonment (upstream nxnative, d70ee900; its profile is not on this branch): 60 / its present interval at boot.

### Offline SSL finalization stops when the count is empty

- **Symptom:** Sonic X Shadow Generations 1.01 goes black before the title screen, with audio still playing. The main thread stays in the `nn::ssl::Finalize` loop at `main+0x1272fd0`.
- **Cause:** Its cleanup loop calls Finalize until the result is nonzero. The offline stub always returned success, even with no SSL initialization reference. The SDK counts references across the C and C++ interfaces and returns `0xca7b` when none remain.
- **Fix:** `hle_net.c` counts those references without creating a network connection. First initialization succeeds, repeat initialization counts another reference and returns `0x1927b`, and Finalize stops succeeding once the count is empty. Socket and handshake behavior are unchanged.

### Eventfds served offline

- **Symptom:** gRPC in Nintendo's online library (NPLN) aborts at startup (`main+0x21f0c7c`) because its poll engine's initializer (`main+0x21f1280`) finds no wakeup fd while socket calls fail offline.
- **Cause:** `nn::socket::EventFd` is Linux's `eventfd` exposed through the bsd service. As a local counter it does not require an active network session, but the offline cut had failed all socket calls indiscriminately.
- **Fix:** implement eventfd counters (descriptors 512..575) directly in `engine/host/hle_net.c`: tracking counts, nonblocking modes and semaphore semantics with `pthread_cond_timedwait` for poll/select.
- **Found on:** [The Legend of Zelda: Ocarina of Time](../../games/0400486024DEC000/README.md).

### An asynchronous play report opens prepo:u

- **Symptom:** crash or abort at the first gameplay transition when sending an asynchronous play report (`nn::prepo::PlayReport::Send`).
- **Cause:** `PlayReport::Send` returns a nontrivial `AsyncContext` in the caller's x8 storage that expects an initialized state and connects to `prepo:u` if unhandled.
- **Fix:** in `engine/host/hle_offline.c`, `h_prepo_SendU` invokes the guest's `nn::prepo::AsyncContext::AsyncContext(Result)` constructor with `RES_OK` via x8, completing the asynchronous telemetry report offline without requiring a service session.
- **Found on:** [The Legend of Zelda: Ocarina of Time](../../games/0400486024DEC000/README.md).

### SDK 19 runtime symbol lookup, svcGetInfo invalid InfoType >= 64, and Oodle LZNA fuzzSafe

- **Symptom:** abort during early boot on SDK 19 titles that call `nn::ro::InitializeForRuntime` / `nn::ro::LookupNextSymbol` or probe invalid `svcGetInfo` info types (`>= 64`, checking that `x1` is preserved), and aborts inside `OodleLZ_Decompress` when decoding LZNA streams during shader split or runtime streaming.
- **Cause:** `hle_ro.c` lacked `nn::ro::InitializeForRuntime` and `nn::ro::LookupNextSymbol` (`RTLD_NEXT`); `hle_svc.c` returned `0` and overwrote `x1` with `0` for unknown `svcGetInfo` IDs instead of returning Horizon's `ResultInvalidEnumValue` (`0xf001`) while preserving `x1`; and `hle_oodle.c` unconditionally passed `fuzzSafe=1`, which Oodle LZNA (header decoder 5) rejects.
- **Fix:** add `guest_sym_next` (`engine/host/loader.c`) and `h_ro_InitializeForRuntime` / `h_ro_LookupNextSymbol` (`engine/host/hle_ro.c`), return `0xf001` without clobbering `x1` for `id >= 64` in `engine/host/hle_svc.c` (except ThreadTickCount's older ID `0xF0000002`, which Horizon still answers and which is answered as ThreadTickCount), and pass `fuzzSafe=1` only for the Oodle decoders that support it, Kraken (6), Mermaid/Selkie (10) and Leviathan (12), not LZNA (5) or Bitknit (11) (`engine/host/hle_oodle.c`).
- **Found on:** NBA 2K26 (`0100CBF022E18000`, update 1.03, Nintendo SDK 19.3.11).

### Older SDK ControllerSupportArg reads past buffer end in ctrl_arg_parse

- **Symptom:** heap/stack buffer-overflow or segfault in `ctrl_arg_parse` (`engine/host/pad_join.h`) when `nn::hid::ShowControllerSupport` passes an older SDK's shorter `ControllerSupportArg` struct.
- **Cause:** `ctrl_arg_parse` unconditionally copied `a->color` (from `b + 7`) and `a->text[0..7]` (from `b + 0x28 + i * 0x81`) before checking `a->color_on` and `a->text_on`, reading up to `0x430` bytes even when both flags were `0` and the caller's struct ended earlier.
- **Fix:** guard the `a->color` copy with `if (a->color_on)` and the `a->text` copy loop with `if (a->text_on)` (`engine/host/pad_join.h`, checked with an `mprotect(..., PROT_NONE)` guard-page test in `engine/host/tests/t_hid.c`).
- **Found on:** DARK SOULS: REMASTERED (`01004AB00A260000`), AYN Thor.
### Inline keyboard UTF-8 callbacks, user-word release guard, and `Appear` delay (`nn::swkbd::InlineKeyboard`)
<!-- an entry of this fork. -->
- **Symptom:** A game using `nn::swkbd::InlineKeyboard` with UTF-8 callbacks (`SetDecidedEnterCallbackUtf8`, `SetChangedStringCallbackUtf8`, `SetMovedCursorCallbackUtf8`, `SetUtf8Mode`) cancels or never receives typed text; or calling `UnsetUserWordInfo` when no words were registered fires the released-user-words callback unexpectedly; or opening the host text dialog on the very first `Calc` tick after `Appear` collides with the game's screen transition.
- **Cause:** `hle_swkbd.c` only hooked the UTF-16 `InlineKeyboard` callbacks, set `released_due = 1` unconditionally in `UnsetUserWordInfo`, and always prompted on the first `Calc` tick after `Appear` (`pending = 1`).
- **Fix:** `hle_swkbd.c` now hooks the UTF-8 `InlineKeyboard` callbacks (`ikb_str_arg_u8`, converting the entered text to UTF-8) and `SetUtf8Mode`, tracks `has_words` in `SetUserWordInfo` / `UnsetUserWordInfo` behind the opt-in `game.tsv` key `ikb_word_guard` (`off` by default) so `released_due` only fires when words were actually registered for games that enable it, and supports an optional per-game `game.tsv` key `ikb_appear_delay` (`0` default = `1` tick, range `0..120`, overridden by `DM_SWKBD_INLINE_DELAY`) for games that need extra `Calc` ticks between `Appear` and the host input box.
- **Found on:** Monster Hunter Stories 2: Wings of Ruin (`0100E21011446000`, `1.5.2`, profile in #1429).
