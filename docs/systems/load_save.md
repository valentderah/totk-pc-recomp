# Load and save UI (1.4.3)

Technical reference for TotK 1.4.3's native Load/Save screens, the `CaptionMgr` and `caption.sav` layouts, and the opt-in native manual save history integration (`native_save_history`, `TOTK_NATIVE_SAVE_HISTORY`, default `0`, `runtime/native_save_history.c`, `recomp/patches-v143.txt`).

For player usage and the F1 Save history browser, see [controls.md](../controls.md#manual-save-history-143) and [settings.md](../settings.md).

## Screens and control flow

TotK 1.4.3 uses a single load list screen and a single confirmation screen for both entry points:

- **`UISystemLoadListScreen` (`SystemLoadList_00`)** — vtable `main+0x3732638`, factory `main+0xcaed30`. Used by both **Pause → System → Load** and **Title → Continue**.
- **`UISystemSaveLoadScreen` (`SystemSaveLoad_00`)** — vtable `main+0x3732cc8`. Shared between Load confirmation (`[screen + 0x19c] == 1`) and Save confirmation (`[screen + 0x19c] == 0`). Save mode does not call `CaptionMgr::getRecord` (`main+0xb49240`).
  - Default focused button on Load confirmation is **Cancel** (`[screen + 0x1b0]`), not **Load** (`[screen + 0x1a8]`).
  - `onDecide` (`main+0xee2a40`) dispatches `mc_GameStartDecide` when confirming Load (`mode == 1 && btn == [screen + 0x1a8]`), or `mc_NormalDecide` otherwise.
- **`UIGameOverScreen`** (`main+0x1d15c5c`) does not open a load list; its Continue action directly calls `CaptionMgr::getLatestSlot()` (`main+0x20c5254`).

### Virtualized scrolling (`N_SlideList_00` + `Pa_ScrollBar_00`)

Unlike BotW's fixed 6-button load screen, TotK's `SystemLoadList_00` already implements a virtualized recycling list with a native scrollbar:

- `UISystemLoadListScreen::postSetup` (`main+0xd4f7a8`) finds `N_SlideList_00` (`[screen + 0x1a0]`), loads `[CaptionMgr + 0x0c]` at `main+0xd4f7f4` as the logical item count, and calls `SlideList::setup` (`main+0xd4f908`).
- `SlideList` key fields:
  - `+0x40`: `int32_t max_row_index` (`count - 1`)
  - `+0x58`: `int32_t physical_slot_count` (`ceil(viewport_h / item_h) + 1`)
  - `+0x60`: `SlideListSlot **physical_slots`
  - `+0x68`: `int32_t item_count_alloc`
  - `+0x70`: `void **items` (stateless 8-byte objects)
  - `+0x88`: `int32_t logical_item_count`
- `UISystemLoadListScreen::setup` (`main+0xba7598`) binds `Pa_ScrollBar_00` (`[screen + 0x1a8]`) to `N_SlideList_00` via `main+0xaa828c`, which automatically scales the thumb and shows/hides the bar.
- As the player scrolls (D-pad, stick, mouse hover/click, or scroll wheel), `SlideListSlot::setLogicalIndex` (`main+0xac1c28`) recycles the physical `PaDataFileBtn` widgets, writes the logical index `0..N-1` directly to `AnimButton + 0x44`, and invokes `PaDataFileBtn::bindRow` (`main+0xcdaa28`).

Because the game owns scrolling, formatting, localization (`LocationMsg/Location` across all 12 languages), badges (`AutoSave`, `Clear` star), and `P_GameCapture_00` thumbnails, supplying a read-only proxy `CaptionMgr` renders archived manual saves completely natively.

## 1.4.3 data layouts

### `CaptionMgr` singleton (`*(uint64_t *)(main + 0x3a816d8)`, GOT `main+0x3967728`)

| Offset | Type | Field |
| --- | --- | --- |
| `+0x00` | `uint64_t` | vtable (`main+0x371a530`) |
| `+0x08` | `int32_t` | `count` (valid records) |
| `+0x0c` | `int32_t` | `capacity` (`6` in vanilla) |
| `+0x10` | `CaptionRecord **` | `records` |
| `+0x48` | `int32_t` | `latest_slot` |
| `+0x4c` | `uint8_t` | `state` (`4` = ready) |

> **Never mutate the real `CaptionMgr` singleton.** `CaptionMgr::getLatestSlot` (`main+0x20c5254`, used by Game Over) copies records into a 6-slot stack `FixedPtrArray`, and `CaptionMgr::~CaptionMgr` (`main+0x20c51a8`) frees records.

### `CaptionRecord` (`0x250` bytes)

| Offset | Type | Field |
| --- | --- | --- |
| `+0x00` | `uint8_t` | `state` (`5` = loaded) |
| `+0x04` | `int32_t` | `slot_id` (`0..5`; for archived entries, set to a valid live anchor slot ID so native load opens `save:/slot_0X/...` and `fs_save_read_from()` redirects reads) |
| `+0xf0` | `uint64_t` | embedded `nn::ui2d::TextureInfo` vtable (copied from a valid live record; `main+0x371a478` in 1.4.3) |
| `+0xf8` | `uint64_t` | `texture_slot_id` (NVN texture pool slot ID, or `~0ull` if absent; `isReady` at `main+0x20c50e8` tests `!= ~0ull`) |
| `+0x100` | `uint32_t` | packed capture size (copied from a valid live record; `0x900100` = 256×144 in 1.4.3) |
| `+0x1d0..+0x1e4` | `int32_t[6]` | `year`, `month`, `day`, `hour` (0..23), `minute`, `second` |
| `+0x1e8` | `uint8_t` | `is_auto_save` (`0` = manual, `1` = auto) |
| `+0x1e9` | `uint8_t` | `is_cleared` (`0`/`1`, drives Clear star badge) |
| `+0x1f0` | `uint64_t` | `location_ptr` (points to `record + 0x200`) |
| `+0x1f8` | `int32_t` | `location_buf_size` (`64`) |
| `+0x200` | `char[64]` | NUL-terminated location key (e.g. `BeginningIsland`, `Dungeon060`) |
| `+0x240` | `uint8_t` | `flags` (`0x03` = valid + has capture texture, `0x01` = valid without texture) |

### `caption.sav` binary format (1.4.3)

- `data_off = u32(buf + 8)` (typically `0x1c0`).
- From `0x28` to `data_off`, 8-byte `(uint32_t hash, uint32_t value)` entries:
  - `0x25f03caa`: `is_auto_save` (`0` = manual)
  - `0xc72044fc`: `is_cleared`
  - `0x9811a3f7`: `year`
  - `0xdfd840d3`: `month` (1..12)
  - `0xbd46f485`: `day` (1..31)
  - `0x23f3d75e`: `hour` (0..23)
  - `0x27853bf7`: `minute` (0..59)
  - `0x5ee50bed`: `second` (0..59)
  - `0xf74e0e8e`: byte offset into `caption.sav` of the NUL-terminated location key
- Embedded thumbnail: `uint32_t` JPEG byte length at `0x470`, followed by a baseline SOF0 256×144 JPEG at `0x474` (`ff d8 ff ... ff d9`). `parse_caption_file()` in `runtime/fs_host.c` also falls back to scanning from `data_off` if `0x474` does not start with `ff d8 ff`.

## Native save history patch sites (`RT_PATCH_PAGE + 0xe60..+0xee0`)

| Offset | Function | Original | Role |
| --- | --- | --- | --- |
| `main+0xd4f7f4` | `UISystemLoadListScreen::postSetup` | `ldr w8, [x8, #0xc]` | Builds merged catalogue and returns `proxy_count` |
| `main+0xd3e34c` | `UISystemLoadListScreen::onOpen` | `ldr x21, [x0, #0x1a0]` | Clears stale pin; if reused screen sees new history or live count, refreshes `SlideList` count and rebinds `Pa_ScrollBar_00` (`main+0xaa828c`) |
| `main+0xcdaa5c` | `PaDataFileBtn::bindRow` | `ldr x9, [x8]` | Ensures thumbnail is resident in the 16-slot LRU cache and returns `proxy_mgr` |
| `main+0xcdabe8` | `PaDataFileBtn::populate` | `ldr x9, [x8]` | Same as `bindRow`, and records the row's per-save playtime (`progress.sav` hash `0xe573f564`) |
| `main+0xba3ab4` | `UISystemSaveLoadScreen::setupDisplay` (Load branch) | `bl 0xb49240` | Serves pinned record and preview texture to the confirmation card, and records its playtime |
| `main+0xb491a8` | `PaDataFileBtn::onDecide` | `bl 0xb49240` | Verifies archived checkpoint digest via `fs_history_path()` and pins the selected entry |
| `main+0xee2a58` | `UISystemSaveLoadScreen::onDecide` | `strb wzr, [x0, #0x2f0]` | In Load mode, re-verifies digest and arms `fs_save_read_from()` (fails closed on tamper/deletion) |
| `main+0xcdadc8` | `PaDataFileBtn::populate` (`T_Day_00`) | `bl 0xba1730` | Appends localized `UI_MENU_PLAY_TIME_HM` onto `T_Day_00` when playtime is available |
| `main+0xba3ccc` | `UISystemSaveLoadScreen::setupDisplay` (`T_Day_00`) | `bl 0xba1730` | Appends localized `UI_MENU_PLAY_TIME_HM` onto `T_Day_00` on the confirmation card |

> **Never patch `CaptionMgr::getRecord` (`main+0xb49240`) directly.** It is a leaf function that does not save `x30`, and it has 8 non-UI callers that iterate `0..5` into fixed 6-slot stack arrays. Patch only its two UI call sites (`main+0xb491a8` and `main+0xba3ab4`).

## Key invariants and design choices

- **Per-save playtime (`progress.sav` hash `0xe573f564`)**: TotK stores integer seconds played at `0x3b988` in `progress.sav` (`progress_play_seconds()` in `runtime/fs_host.c` checks that offset first and falls back to scanning `[0x28 .. data_off)`). Values are cached once in `SavePoint.play_seconds` (for F1 → Game → Save history) and `g_live_play_sec[]` (for live slots), then appended in `UI_MENU_PLAY_TIME_HM` format to `T_Day_00` via a 4-slot guest UTF-16 scratch ring at `main+0xcdadc8` and `main+0xba3ccc`.
- **Live-slot deduplication**: `fs_save_slot_digest()` hashes each valid live manual slot (`is_auto_save == 0`) so a checkpoint that matches the current live manual slot is not shown twice.
- **No hot-path I/O**: Archived entries come from `fs_host.c`'s in-memory index; `caption.sav` metadata is read only when `SystemLoadList_00` opens/refreshes, and JPEG decode (`runtime/third_party/stb_image.h`) + NVN upload happens only on demand when a row is bound and misses the 16-slot LRU cache.
- **Preview texture upload (`nvn_save_preview_upload`)**: Reserves 16 linear `NVN_FORMAT_RGBA8_SRGB` 256×144 texture pool slots above the game's `nvnTexturePoolInitialize` `n` (`max(max_n, 4096) + 64 + k`), backed by one contiguous `mem_kernel_alloc` guest buffer and a static `pool_t` wrapper. Releases the old serial via `gfx_backend()->texture_release()` before reusing a slot. `NVN_FORMAT_RGBA8_SRGB` matches the raw embedded JPEG 1:1.
- **Fail-closed verification**: Archived digests are checked when selecting a row (`main+0xb491a8`) and re-checked on confirm (`main+0xee2a58`). If a checkpoint is corrupted or deleted between row selection and confirm, `fs_save_read_from()` is pointed at a guaranteed nonexistent path (`.invalid-checkpoint-refused`) so the live anchor slot cannot load silently.
- **Two-phase disarm (`native_history_poll`)**: Called from `runtime/ov_input.c` (single atomic read when idle). `READ_ARMED` waits for `LoadingFade_00` or the first redirected file hit before advancing to `READ_LOADING` (because `SystemSaveLoad_00` stays focused for several frames while closing); `READ_LOADING` disarms once `LoadingFade_00` closes and `PlayerStatus_00` stays open for 500 ms (or on another menu opening / timeout).
- **Coexistence with quick load / F1 browser**: Every hook checks `!quicksave_busy()`, and `runtime/quicksave.c` checks `!native_history_reading()` so the F1 Save history browser and native Load screen never interfere.
- **Live toggle**: `native_history_sync_setting()` (called from `window_settings_live()` in `runtime/gfx_present.c` only when `cfg_version()` changes) keeps `rt_patch_switch()` in sync when `TOTK_NATIVE_SAVE_HISTORY` is toggled in F1 → Game.

## Porting to another game version

1. Locate `UISystemLoadListScreen` (`SystemLoadList_00`), `UISystemSaveLoadScreen` (`SystemSaveLoad_00`), `CaptionMgr` singleton, `CaptionMgr::getRecord`, `PaDataFileBtn::bindRow`/`populate`/`onDecide`, and `SlideList::bindScrollBar`.
2. Verify `CaptionMgr`, `CaptionRecord`, embedded `TextureInfo` (`+0xf0` vtable, `+0x100` packed size), and `caption.sav` offsets/hashes match that version.
3. Confirm all 7 enclosing functions save `x30`, allocate 7 free 16-byte-aligned patch-page slots, and verify original instruction words in `recomp/patches-v<ver>.txt`.
4. Update the site and offset checks of `tests/native_save_history_test.py`, then test on a disposable profile with >6 total entries (live + archived): scrolling + scrollbar, confirmation preview color match, archived load + disarm from both Pause and Title, live slot load (zero redirects), corrupt checkpoint fail-closed, default-off (`TOTK_NATIVE_SAVE_HISTORY` unset), and F1 Save history coexistence.
