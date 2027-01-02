#!/system/bin/sh
# Experimental Android/Bionic runtime. No Debian, X server or Linux loader.
set -eu
files=${FXD_FILES:?FXD_FILES must identify the app private files directory}
base="$files/gow3port"
runtime="$base/arm64"
python="$runtime/python/bin/python3.13"
export HOME="$files/home/gow3port" TMPDIR="$base/tmp" XDG_RUNTIME_DIR="$base/tmp"
export PATH=/system/bin
export LD_LIBRARY_PATH="$runtime/lib:$runtime/python/lib"
export PYTHONHOME="$runtime/python" PYTHONPATH="$base/scripts" PYTHONUTF8=1
export FEX_APP_CONFIG_LOCATION="$HOME/.fex-emu/" FEX_APP_DATA_LOCATION="$HOME/.fex-emu/" FEX_APP_CACHE_LOCATION="$HOME/.cache/fex-emu/"
export GOW3_BIONIC_RUNNER="$base/run-bionic.sh"
export GOW3_CONFIG="$base/gow3.ini"
mkdir -p "$TMPDIR" "$HOME/.fex-emu" "$HOME/.cache/fex-emu" "$base/user" "$base/logs"
[ -f "$GOW3_CONFIG" ] || cp "$base/gow3.default.ini" "$GOW3_CONFIG"
setting() { sed -n "s/^$1=//p" "$GOW3_CONFIG" | tail -n 1; }
chip=$("$runtime/bin/kgsl-chip-id" 2>/dev/null || true)
turnip=${GOW3_BIONIC_DRIVER:-auto}
case "$turnip" in
 auto) case "$chip" in 0x44??????) turnip=gen8 ;; 0x07??????|0x43020[01]00|0x43030b00|0x43050a01|0x43050b00|0x43051401) turnip=adreno7xx ;; *) turnip=system ;; esac ;;
 gen8|adreno7xx|system|custom) ;;
 *) echo "Invalid Bionic driver selection: $turnip" >&2; exit 2 ;;
esac
# Mali test build: the Adreno-only parts (Turnip's chip mode, KGSL full speed) only with a Turnip driver on an Adreno phone.
adreno=0
case "$turnip" in gen8|adreno7xx) adreno=1 ;; esac
[ -e /dev/kgsl-3d0 ] || adreno=0
export GOW3_KGSL_FULL_SPEED=$adreno
unset VK_DRIVER_FILES VK_ICD_FILENAMES VK_LAYER_PATH GOW3_LSFG LSFG_CONFIG GOW3_LSFG_STATE_FILE GOW3_LSFG_LIB
if [ "$turnip" = gen8 ] || [ "$turnip" = adreno7xx ]; then
 export GOW3_VULKAN_DRIVER="$runtime/drivers/$turnip/libvulkan_freedreno.so"
 [ -f "$GOW3_VULKAN_DRIVER" ] || { echo "Bundled $turnip driver is missing" >&2; exit 2; }
elif [ "$turnip" = custom ]; then
 custom=${GOW3_CUSTOM_VULKAN_DRIVER:-}
 case "$custom" in "$files"/gpu-drivers/*/*.so) ;; *) echo 'Invalid custom driver path' >&2; exit 2 ;; esac
 [ -f "$custom" ] || { echo 'Selected custom driver is missing; select a driver on Home' >&2; exit 2; }
 export GOW3_VULKAN_DRIVER="$custom"
 # Companion libraries supplied in the package resolve beside the selected driver.
 export LD_LIBRARY_PATH="$LD_LIBRARY_PATH:${custom%/*}"
else unset GOW3_VULKAN_DRIVER; fi
echo "Bionic Vulkan selection: $turnip${GOW3_VULKAN_DRIVER:+ ($GOW3_VULKAN_DRIVER)}"
[ -z "${GOW3_GPU_AUTO_REASON:-}" ] || echo "Driver choice: $GOW3_GPU_AUTO_REASON"
export GOW3_ANDROID_INPUT=1 GOW3_PAD_FILE="$base/android-pad.state" GOW3_PAD_QUIET=1
export GOW3_RUMBLE_FIFO="$base/rumble.fifo" # the vibration (Rumble.java)
export GOW3_BATTERY_FILE="$base/battery.state" # for the performance meter (GameActivity.java, gow3_perf_stats.cpp)
export GOW3_IME_FILE="$base/ime.request" GOW3_AUDIO_FIFO="$base/audio.fifo"
export GOW3_PRESENT_SOCKET="$base/present.sock"
export GOW3_READBACK_LINEAR=1
export GOW3_COPY_GPU_BUFFERS=1
# Phones with less than 14 GB: a match of WWE 2K23 filled an 8 GB phone, which then swapped all the time (1 FPS)
# and closed the app. Uploads give their memory back at once, idle threads get small lookup tables, and the
# graphics memory of the game lives in a file (src/runtime_memory.c).
if [ "$(awk '/^MemTotal:/{print $2}' /proc/meminfo 2>/dev/null || echo 0)" -lt 14000000 ]; then
 mkdir -p "$base/out"
 export GOW3_LOW_MEMORY=${GOW3_LOW_MEMORY:-1} GOW3_FEX_DYNAMIC_L1=${GOW3_FEX_DYNAMIC_L1:-1}
 export GOW3_MEMORY_FILE=${GOW3_MEMORY_FILE-$base/out/graphics-memory.bin}
 # Memory of old copies of game buffers is not used again (gow3_reuse.h): a likely cause of graphics chip crashes
 # under 9 GB (Snapdragon logs of 2027-01-01 and 02). GOW3_REUSE_BUFFERS=1 turns it on again.
 export GOW3_REUSE_BUFFERS=${GOW3_REUSE_BUFFERS:-0}
fi
echo "Memory saving: ${GOW3_LOW_MEMORY:-0}"
# Speed measurements in the log, as long as matches of WWE 2K23 do not run well.
export GOW3_FRAME_STATS=${GOW3_FRAME_STATS:-1}
# In a match the phone tries new speed-ups one after the other and keeps the fastest set (gow3_speed_test.h).
# 14: those that were faster in the first test (2026-12-25) are always on; 64: sharper textures (GOW3_MIP_BIAS). 512: the
# command thread rests while it waits (gow3_labels.h; until 2026-12-26 it did not really rest and only made heat). Not 1024: 10 % slower in 16 turns (2026-12-26).
export GOW3_SPEED_TEST=${GOW3_SPEED_TEST:-1} GOW3_TUNE=${GOW3_TUNE:-590}
# WWE 2K23 draws at the size of the setting from the start (src/runtime_wwe2k23.c).
if [ -z "${GOW3_GAME_RES:-}" ]; then
 case "$(setting render_resolution)" in
  240p|360p|640x360) GOW3_GAME_RES=640x360 ;; 424p|752x424) GOW3_GAME_RES=704x396 ;; 480p|854x480) GOW3_GAME_RES=832x468 ;;
  ''|540p|960x540) GOW3_GAME_RES=960x540 ;; 720p|1280x720) GOW3_GAME_RES=1280x720 ;;
  800p|900p|1600x900) GOW3_GAME_RES=1600x900 ;; *) GOW3_GAME_RES=1920x1080 ;;
 esac
fi
export GOW3_GAME_RES
# The screen gets a 1920x1080 picture: a smaller one is enlarged along its edges (post_process.frag), and its
# textures are taken a little sharper.
export GOW3_SCREEN_W=1920 GOW3_SCREEN_H=1080
if [ -z "${GOW3_SHARP_SCALING:-}" ]; then # the setting "Upscale": off, soft or sharp
 case "$(setting fsr1)/$(setting rcas)" in 1/0) GOW3_SHARP_SCALING=0.15 ;; 1/*) GOW3_SHARP_SCALING=0.4 ;; *) GOW3_SHARP_SCALING=0 ;; esac
fi
export GOW3_SHARP_SCALING
if [ -z "${GOW3_MIP_BIAS:-}" ]; then
 case "$GOW3_GAME_RES" in 1920x*|1600x*) GOW3_MIP_BIAS=0 ;; 1280x*) GOW3_MIP_BIAS=-0.4 ;; *) GOW3_MIP_BIAS=-0.6 ;; esac
fi
export GOW3_MIP_BIAS
# "Fast pictures": the driver is told which formats a picture is used in, so it can store it in tiles and compressed
# (image_formats.h). Off in the settings: as before 2026-12-25.
case "$(setting picture_storage)" in 0) GOW3_FORMAT_LISTS=${GOW3_FORMAT_LISTS:-0} ;; *) GOW3_FORMAT_LISTS=${GOW3_FORMAT_LISTS:-1} ;; esac
export GOW3_FORMAT_LISTS
# "Steady FPS": the arena is drawn with less detail while the graphics chip cannot keep up (gow3_coarse.h).
case "$(setting steady_fps)" in 0) GOW3_STEADY_FPS=${GOW3_STEADY_FPS:-0} ;; *) GOW3_STEADY_FPS=${GOW3_STEADY_FPS:-1} ;; esac
export GOW3_STEADY_FPS
# The phone is told how much work a picture is, for clocks that fit it (gow3_power_hint.h).
case "$(setting power_hint)" in 0) GOW3_POWER_HINT=${GOW3_POWER_HINT:-0} ;; *) GOW3_POWER_HINT=${GOW3_POWER_HINT:-1} ;; esac
export GOW3_POWER_HINT
# "Frame generation": a made picture between two pictures of a match (motion_pass.h).
# Mali test build: off unless switched on in the settings.
case "$(setting frame_gen)" in 1) GOW3_FRAME_GEN=${GOW3_FRAME_GEN:-1} ;; *) GOW3_FRAME_GEN=${GOW3_FRAME_GEN:-0} ;; esac
export GOW3_FRAME_GEN
probe="$runtime/bin/gow3-probe"
case ${1:-game} in vulkan) exec "$probe" --vulkan-only ;; esac
out="$base/out"
mkdir -p "$out"
# "Graphics chip mode": Turnip draws in tiles (in the chip's own small memory) or straight into the phone's memory; other drivers do
# not know it. Auto: the first match finds out what is faster with this driver and picture size (gow3_gpu_mode.h), and it is kept. Starts
# that ended before it was known are counted; after four the driver chooses for itself again.
if [ "$adreno" != 1 ]; then unset TU_DEBUG TU_DEBUG_FILE GOW3_GPU_MODE_STATE GOW3_GPU_MODE_KEY GOW3_GPU_MODE_TEST; echo "Graphics chip mode: not used (no Turnip on this phone)"
else
case "$(setting gpu_mode)" in tiles) TU_DEBUG=${TU_DEBUG:-gmem} ;; direct) TU_DEBUG=${TU_DEBUG:-sysmem} ;; esac
if [ -n "${TU_DEBUG:-}" ]; then export TU_DEBUG; echo "Graphics chip mode: $TU_DEBUG"
else
 export TU_DEBUG_FILE="$out/gpu-mode.now" GOW3_GPU_MODE_STATE="$out/gpu-mode.state"
 export GOW3_GPU_MODE_KEY="$turnip ${GOW3_VULKAN_DRIVER:-} $GOW3_GAME_RES"
 mode=
 [ "$(head -n 1 "$GOW3_GPU_MODE_STATE" 2>/dev/null)" != "$GOW3_GPU_MODE_KEY" ] || mode=$(sed -n 2p "$GOW3_GPU_MODE_STATE")
 case "$mode" in
  auto|sysmem|gmem) echo "Graphics chip mode: $mode, measured in an earlier match" ;;
  'trying 4') mode=auto; echo "Graphics chip mode: auto, no match was long enough to measure it" ;;
  *) case "$mode" in 'trying '[1-3]) next=$((${mode#trying }+1)) ;; *) next=1 ;; esac
   printf '%s\ntrying %s\n' "$GOW3_GPU_MODE_KEY" "$next" > "$GOW3_GPU_MODE_STATE"
   export GOW3_GPU_MODE_TEST=1; mode=auto; echo "Graphics chip mode: measured in the first match" ;;
 esac
 case "$mode" in sysmem|gmem) echo "$mode" > "$TU_DEBUG_FILE" ;; *) echo > "$TU_DEBUG_FILE" ;; esac
fi
fi
# There only while the phone takes its first hint: the game ended in that moment the last time. Off and on in the settings tries again.
export GOW3_POWER_HINT_TRYING="$out/power-hint.trying"
if [ "$(setting power_hint)" = 0 ]; then rm -f "$GOW3_POWER_HINT_TRYING"; echo "Power hints: off in the settings"
elif [ -e "$GOW3_POWER_HINT_TRYING" ]; then echo "Power hints: left out, the game ended with them the last time"; GOW3_POWER_HINT=0; fi
# WWE 2K23 loads its matches with its own 30 FPS mode when no more is wanted; whether that works on this phone stands here.
export GOW3_RATE_STATE=${GOW3_RATE_STATE-$out/match-rate-1.state}
export GOW3_SIZE_STATE=${GOW3_SIZE_STATE-$out/picture-size.state}
# GOW3_GAME_DIR: the game's folder (eboot.bin, sce_module, sce_sys). Default: gow3port/game.
game=${GOW3_GAME_DIR:-$base/game}
[ -f "$game/eboot.bin" ] || { echo "Game missing: $game (no eboot.bin)" >&2; exit 2; }

# GOW3_PATCH_DIR: an update folder (eboot.bin, sce_sys) laid over the game at start. The merged
# read-only view (scripts/game_update.py) is what prepare/patches/probe use; both dumps stay intact.
update_view=
if [ -n "${GOW3_PATCH_DIR:-}" ]; then
    [ -f "$GOW3_PATCH_DIR/eboot.bin" ] || { echo "Update missing: $GOW3_PATCH_DIR (no eboot.bin)" >&2; exit 2; }
    if ! update_view=$("$python" "$base/scripts/game_update.py" view "$game" "$GOW3_PATCH_DIR" "$out"); then
        echo "Game update: cannot combine the game and its update (see above)" >&2
        exit 2
    fi
    game=$update_view
    echo "Game and update combined from $GOW3_PATCH_DIR" >&2
    trap 'if [ -n "${update_view:-}" ]; then "$python" "$base/scripts/game_update.py" remove "$update_view" 2>/dev/null || true; fi' EXIT
fi


vulkan_status=ok
"$probe" --vulkan-only || { echo 'Bionic Vulkan driver initialization failed' >&2; exit 4; }
"$runtime/bin/gow3-prepare" "$game" "$out"
# Graphics options, patch selection and the direct memory (DMEM)/VBlank the selected patches need.
# GOW3_DEVICE_MEM_MB lets launch_env.py gate the patches by the device's RAM (insufficient-memory-budget).
mem_kb=$(awk '/^MemTotal:/{print $2}' /proc/meminfo 2>/dev/null || true)
[ -n "$mem_kb" ] && [ "$mem_kb" -gt 0 ] && export GOW3_DEVICE_MEM_MB=${GOW3_DEVICE_MEM_MB:-$((mem_kb/1024))}
# Select game rendering resolution directly.
export GOW3_ANDROID_PORT=1
unset GOW3_ANDROID_FSR_FIXED_OUTPUT GOW3_RENDER_RES GOW3_PATCH_INPUT_RES
export GOW3_UPSCALER=none
export GOW3_FSR1=0
export GOW3_RCAS=0
eval "$("$python" "$base/scripts/launch_env.py" --game "$game" --config "$GOW3_CONFIG" --state "$out/graphics_state.json" --shell)"
# Report what will actually be patched into the verified CUSA01715 eboot, not
# merely the preset selected by the UI. scripts/patches.py checks the signature
# and original bytes again before writing patches.bin.
echo "GOW3_NATIVE_RESOLUTION: status=${GOW3_RESOLUTION_STATUS:-unknown} patch=${GOW3_PATCH_INPUT_RES:-standard}"
echo "Game language: system_param=${GOW3_LANGUAGE:-1} (1=English, 7=Portuguese, 17=Portuguese-Brazil)"
# The retail pool is 5056 MiB; the resolution/texture patches ask for more (7104+ for the default
# set). On a phone RAM is the binding constraint: lower the patch set / resolution if the app is
# killed. See docs/ANDROID_PORT.md.
export GOW3_DMEM_MB=${GOW3_DMEM_MB:-0}
if [ "${GOW3_PATCH_STATUS:-}" = unsupported-title ]; then
    # Another game: no patches, so it gets the memory split its own eboot.bin asks for (0 here), and
    # a PS4 function that is missing is written to the log instead of ending the game.
    export GOW3_MISSING_IMPORTS=${GOW3_MISSING_IMPORTS:-continue}
elif ! [ "$GOW3_DMEM_MB" -ge 5056 ] 2>/dev/null; then
    export GOW3_DMEM_MB=7104
fi
export GOW3_VBLANK_HZ=${GOW3_VBLANK_HZ:-0}; [ "${GOW3_VBLANK_HZ:-0}" -ge 1 ] 2>/dev/null || export GOW3_VBLANK_HZ=60
echo "Texture integrity: title=${GOW3_GAME_TITLE:-unknown} version=${GOW3_GAME_VERSION:-unknown} patch=${GOW3_PATCH_STATUS:-unknown} shadows=${GOW3_SHADOWS_REQUESTED:-unknown}(${GOW3_SHADOWS_STATUS:-unknown}) readback_linear=${GOW3_READBACK_LINEAR:-1}(${GOW3_READBACK_LINEAR_SOURCE:-unknown}) deferred=${GOW3_DEFERRED_READBACK:-unknown} stale=${GOW3_STALE_READBACK:-unknown} dmem=${GOW3_DMEM_MB}MiB vblank=${GOW3_VBLANK_HZ}Hz turnip=${turnip}"
# Mali PanVK safe profile (from erickmendes22's GoW3 Mali work, 2.1.8 to R17). Only for the PanVK driver
# (libvulkan_panfrost.so); Snapdragon and the phone's own driver are not changed. Off: GOW3_MALI_SAFE_MODE=0.
case "${GOW3_VULKAN_DRIVER:-}" in
 */libvulkan_panfrost.so)
  if [ "${GOW3_MALI_SAFE_MODE:-1}" != 0 ]; then
   export GOW3_GPU_COMPILER_WORKERS=1 GOW3_BACKGROUND_WARMUP=0 GOW3_VK_MAX_IN_FLIGHT=2
   export GOW3_VIDEOOUT_LABEL_RETIRE=1 GOW3_FRAMES_AHEAD=1 GOW3_DEFERRED_READBACK=0 GOW3_STALE_READBACK=0
   # A guest picture is given back only after it was shown (Bachata S4).
   export GOW3_PRESENT_THREAD=0
   # PanVK can render into the screen's buffers, but the screen may stay black: the finished picture is copied by the
   # processor into a plain buffer instead. 0 tries the direct way.
   export GOW3_MALI_CPU_PRESENT=${GOW3_MALI_CPU_PRESENT:-1}
   # PanVK V3 Mali CSF defaults (Bachata 0.2.5).
   export PANVK_KBASE_GPU_SEMAPHORE_WAITS=${PANVK_KBASE_GPU_SEMAPHORE_WAITS:-0}
  # The GPU cannot read the game's BC textures; the driver keeps a decoded copy of each, four times its size or more.
  # 16-byte AFRC blocks for those copies (slightly lossy). A driver without the setting ignores it; the log's
  # "Pictures:" line shows the size of a BC7 picture either way. Off: PANVK_BC_AFRC=0.
  export PANVK_BC_AFRC=${PANVK_BC_AFRC:-16}
  # Large BC textures at half size: faux123 v2.0.0 ignored the line above on Mali-G610 and the game ran out of
  # memory. Off: GOW3_BC_HALF=0.
  export GOW3_BC_HALF=${GOW3_BC_HALF:-1}
   export PANVK_KBASE_SKIP_HEAP_OPS=${PANVK_KBASE_SKIP_HEAP_OPS:-0} PANVK_ZS_PRELOAD_ALWAYS=${PANVK_ZS_PRELOAD_ALWAYS:-0}
   # Mali GPU detector (test build): the last GPU jobs are printed when the chip stops, and the first submissions are
   # waited for one by one so the log names the one that never finished. 0 turns either off.
   export GOW3_MALI_GPU_TRACE=${GOW3_MALI_GPU_TRACE:-1} GOW3_MALI_SYNC_SUBMIT=${GOW3_MALI_SYNC_SUBMIT:-600}
   # GPU time per render pass and dispatch every 5 s, so a slow picture names the pass that takes the time.
   export GOW3_GPU_PROFILE=${GOW3_GPU_PROFILE:-1}
   # A wait of the command queues that does not end in 8 s is logged and skipped (liverpool.cpp). 0: wait on.
   export GOW3_SKIP_STUCK_WAITS=${GOW3_SKIP_STUCK_WAITS:-1}
   echo "PanVK Mali safety: compile=1 warmup=off gpu_submits=2 frames_ahead=1 deferred=off stale=off cpu_present=$GOW3_MALI_CPU_PRESENT gpu_detector=$GOW3_MALI_GPU_TRACE sync_submits=$GOW3_MALI_SYNC_SUBMIT gpu_profile=$GOW3_GPU_PROFILE"
  fi ;;
esac
profile_file="$out/texture-profile.json"
profile_supported=false
[ "${GOW3_PATCH_STATUS:-}" = validated ] && profile_supported=true
printf '%s\n' "{\"title_id\":\"${GOW3_GAME_TITLE:-unknown}\",\"app_version\":\"${GOW3_GAME_VERSION:-unknown}\",\"eboot_sha256\":\"${GOW3_EBOOT_SHA256:-unavailable}\",\"supported\":${profile_supported},\"reason\":\"${GOW3_PATCH_STATUS:-unknown}\"}" > "$profile_file"
"$python" "$base/scripts/texture_diagnostics.py" --out "$out/texture_integrity.json" --profile "$profile_file" --turnip "${turnip}" --dmem "${GOW3_DMEM_MB}" --vblank "${GOW3_VBLANK_HZ}" --vulkan-status "${vulkan_status}"
"$python" "$base/scripts/patches.py" --out "$out" --extra "${GOW3_PATCHES:-}" \
    --game-dir "$game" --patches-dir "${GOW3_PATCHES_DIR:-$base/patches}" \
    --patches-config "${GOW3_PATCHES_CONFIG:-$base/patches.json}"


# Two threads for the drawing (gow3_two_threads.h), off: at the 30 FPS of WWE 2K23 they only cost memory and heat
# (test of 2026-12-25). GOW3_TRY_TWO_THREADS=1 tries them in every match, as long as the game does not stop with
# them. A new version of the app tries them again.
two_threads="$out/two-threads"
two_threads_for=$(stat -c %s-%Y "$runtime/lib/libgow3gpu.so" 2>/dev/null || echo unknown)
[ "$(cat "$two_threads.version" 2>/dev/null || true)" = "$two_threads_for" ] || rm -f "$two_threads.state"
echo "$two_threads_for" > "$two_threads.version"
if [ -z "${GOW3_DRAW_PIPE:-}" ] && [ "${GOW3_TRY_TWO_THREADS:-0}" = 1 ]; then
 case "$(cat "$two_threads.state" 2>/dev/null || true)" in
  trying|stopped)
   echo "Two drawing threads: off, the game stopped with them last time"
   echo stopped > "$two_threads.state"
   GOW3_DRAW_PIPE=0 ;;
  *) GOW3_DRAW_PIPE=try ;;
 esac
fi
export GOW3_DRAW_PIPE=${GOW3_DRAW_PIPE:-0} GOW3_DRAW_PIPE_STATE="$two_threads.state"
# Now and then the second thread's copy of the registers is compared with the first one's.
export GOW3_PIPE_VERIFY=${GOW3_PIPE_VERIFY:-1009}

cd "$base"
echo "Bionic: driver=$turnip chip=$chip; starting ${GOW3_GAME_TITLE:-the game} ${GOW3_GAME_VERSION:-}"
# "Ahead-of-time code": the game's program was translated for this phone before (scripts/native_code.py) and runs with
# the other processor part (cpu/aot). Without it, or when that fails, FEX translates while the game runs, as always.
# Outside of gow3port: a new version of the app keeps it.
native="$files/native-code"
native_library=
unset BB_AOT BB_AOT_MISS_LOG
case "${GOW3_NATIVE_CODE:-$(setting native_code)}" in
 1)
  if native_library=$(exec "$python" "$base/scripts/native_code.py" --out "$native" --boot "$out/boot-linked.bin" --game "$game" \
      --compiler "$runtime/aot/libbbrecomp.so" --bundle "$runtime/aot/bundle" --catalog "$runtime/aot/catalog.txt" --misses "$native/misses.log")
  then
   export BB_AOT="$native_library" BB_AOT_MISS_LOG="$native/misses.log" LD_LIBRARY_PATH="$runtime/aot/lib:$LD_LIBRARY_PATH"
   if [ -f "$native/fresh" ]; then
    rm -f "$native/fresh"
    echo "AOT: finished, the game waits for the player"
    exit 30
   fi
   echo "AOT: on"
  else native_library=; echo "AOT: not used this time, the game starts the usual way"; fi ;;
 *) echo "AOT: off in the settings" ;;
esac
echo "AOT progress: 100"
started_at=$(date +%s)
[ "${adreno:-0}" != 1 ] || "$probe" --chip-normal || true # the wish for full speed holds for the whole phone (gpu/shim/gow3_chip_speed.h)
"$probe" "$out/boot-linked.bin" --content-profile "$out/content.bin" --patches "$out/patches.bin" \
 --app0 "$game" --user "$base/user" --timeout "${GOW3_TIMEOUT:-0}" && code=0 || code=$?
[ "${adreno:-0}" != 1 ] || "$probe" --chip-normal || true
if [ -n "$native_library" ]; then
 "$python" "$base/scripts/native_code.py" --out "$native" --ended "$code" $(($(date +%s)-started_at)) || true
 [ "$code" != 22 ] || echo "AOT: a place of the game was not translated yet. The next start adds it."
fi
# A crash (not a stop from outside: 130, 137, 143) while the second thread was in use.
case "$code" in
 13[1-6]|139)
  case "$(cat "$two_threads.state" 2>/dev/null || true)" in
   trying|kept) echo stopped > "$two_threads.state"; echo "The game stopped with two drawing threads: off at the next start" ;;
  esac ;;
esac
exit "$code"
