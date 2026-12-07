#!/usr/bin/env bash
set -euo pipefail

script_dir="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
default_probe_comp="$script_dir/fixture/bk_probe_comp"
probe_symbol="bk_open_framework_probe_marker"

usage() {
  cat <<'USAGE'
Usage: probe.sh [--profile minimal|robot] --sdk-dir PATH [--solution-dir PATH]
                [--probe-component PATH] [--config-mode on|off|both]
                [--build] [--clean-build]

Profiles:
  minimal  Validate/build against pure SDK project (bk_avdk_smp/projects/app). Does NOT use bk_solution_ai.
  robot    Validate/build against robot solution project (bk_solution_ai/projects/beken_robot). Default if --solution-dir is given.

Options:
  --probe-component PATH     External component fixture to inject into AP and CP (default: fixture/bk_probe_comp).
  --config-mode on|off|both  Verify Kconfig enabled ('on'), disabled ('off'), or both sequentially (default: both).
  --build                    Execute AP/CP builds using an isolated temporary PROJECT_DIR copy, verify all-app.bin,
                             and run nm symbol checks on AP (bk7259_ap) and CP (bk7259).
  --clean-build              Allow removing an existing <SDK_DIR>/build/bk7259/<project> directory before probing.
USAGE
}

profile=""
chip="bk7259"
solution_dir=""
sdk_dir=""
probe_comp_dir="$default_probe_comp"
config_mode="both"
run_build=0
clean_build=0

while [ "$#" -gt 0 ]; do
  case "$1" in
    --profile) profile=${2:?missing value}; shift 2 ;;
    --chip) chip=${2:?missing value}; shift 2 ;;
    --solution-dir) solution_dir=${2:?missing value}; shift 2 ;;
    --sdk-dir) sdk_dir=${2:?missing value}; shift 2 ;;
    --probe-component) probe_comp_dir=${2:?missing value}; shift 2 ;;
    --config-mode) config_mode=${2:?missing value}; shift 2 ;;
    --build) run_build=1; shift ;;
    --clean-build) clean_build=1; shift ;;
    -h|--help) usage; exit 0 ;;
    *) echo "ERROR: unknown argument: $1" >&2; usage >&2; exit 2 ;;
  esac
done

case "$config_mode" in
  on|off|both) ;;
  *) echo "ERROR: invalid --config-mode '$config_mode' (expected on, off, or both)" >&2; exit 2 ;;
esac

if [ -z "$profile" ]; then
  if [ -n "$solution_dir" ]; then
    profile="robot"
  else
    profile="minimal"
  fi
fi

for comp_req in \
  "$probe_comp_dir/Kconfig" \
  "$probe_comp_dir/CMakeLists.txt" \
  "$probe_comp_dir/include/bk_probe_comp.h" \
  "$probe_comp_dir/src/bk_probe_comp.c"; do
  if [ ! -f "$comp_req" ]; then
    echo "ERROR: missing probe component fixture file: $comp_req" >&2
    exit 3
  fi
done

case "$profile" in
  minimal)
    if [ -z "$sdk_dir" ]; then
      echo "ERROR: --sdk-dir is required for minimal profile" >&2
      exit 2
    fi
    project_name="app"
    project_dir="$sdk_dir/projects/app"
    ;;
  robot)
    if [ -z "$solution_dir" ]; then
      echo "ERROR: --solution-dir is required for robot profile" >&2
      exit 2
    fi
    project_name="beken_robot"
    project_dir="$solution_dir/projects/beken_robot"
    ;;
  *)
    echo "ERROR: unsupported --profile '$profile' (expected minimal or robot)" >&2
    exit 2
    ;;
esac

config_name="defconfig"
if [ "$chip" = "bk7258" ]; then
  config_name="config"
fi
ap_defconfig="$project_dir/ap/config/${chip}_ap/${config_name}"
cp_defconfig="$project_dir/cp/config/${chip}/${config_name}"

for required in \
  "$project_dir/Makefile" \
  "$project_dir/CMakeLists.txt" \
  "$project_dir/ap/CMakeLists.txt" \
  "$project_dir/cp/CMakeLists.txt" \
  "$ap_defconfig" \
  "$cp_defconfig" \
  "$project_dir/cp/config/${chip}/usr_gpio_cfg.h"; do
  if [ ! -f "$required" ]; then
    echo "ERROR: missing required entry point or board file: $required" >&2
    exit 3
  fi
done

sdk_build_root="${sdk_dir:-<SDK_DIR>}"
build_dir="$sdk_build_root/build/${chip}/$project_name"
artifact="$build_dir/package/all-app.bin"

printf '%s\n' \
  "Profile: $profile" \
  "Chip: $chip" \
  "Probe component: $probe_comp_dir (symbol: $probe_symbol)" \
  "Config mode: $config_mode" \
  "Source AP entry (read-only): $project_dir/ap/CMakeLists.txt" \
  "Source CP entry (read-only): $project_dir/cp/CMakeLists.txt" \
  "Isolated injection mode: temporary PROJECT_DIR copy (never modifies SDK/solution source tree)" \
  "Expected AP build dir: $build_dir/${chip}_ap" \
  "Expected CP build dir: $build_dir/${chip}" \
  "Expected artifact: $artifact"

if [ "$run_build" -eq 0 ]; then
  printf '%s\n' "PASS: entry-point and probe fixture inspection completed for profile '$profile'"
  exit 0
fi

if [ -z "$sdk_dir" ]; then
  echo "ERROR: --sdk-dir is required with --build" >&2
  exit 4
fi
if [ ! -d "$sdk_dir" ]; then
  echo "ERROR: SDK directory does not exist: $sdk_dir" >&2
  exit 5
fi

if [ -e "$build_dir" ] && [ "$clean_build" -eq 0 ]; then
  echo "Incremental mode: reusing existing build directory: $build_dir"
fi

nm_tool=""
for candidate in arm-none-eabi-nm llvm-nm nm; do
  if command -v "$candidate" >/dev/null 2>&1; then
    nm_tool="$candidate"
    break
  fi
done
if [ -z "$nm_tool" ]; then
  echo "ERROR: no nm tool (arm-none-eabi-nm / llvm-nm / nm) found in PATH" >&2
  exit 5
fi

if [ "$clean_build" -eq 0 ]; then
  work_root="$sdk_dir/.probe_work/$profile"
  work_project_dir="$work_root/projects/$project_name"
  mkdir -p "$work_root/projects"
  python3 - "$project_dir" "$work_project_dir" <<'PY_SYNC'
import os, shutil, sys
src_root, dst_root = sys.argv[1], sys.argv[2]
for dirpath, _, filenames in os.walk(src_root):
    rel = os.path.relpath(dirpath, src_root)
    dst_dir = os.path.join(dst_root, rel) if rel != "." else dst_root
    os.makedirs(dst_dir, exist_ok=True)
    for fn in filenames:
        sp = os.path.join(dirpath, fn)
        dp = os.path.join(dst_dir, fn)
        if os.path.exists(dp):
            with open(sp, "rb") as f1, open(dp, "rb") as f2:
                if f1.read() == f2.read():
                    continue
        shutil.copy2(sp, dp)
PY_SYNC
else
  work_root="$(mktemp -d)"
  work_project_dir="$work_root/projects/$project_name"
  mkdir -p "$work_root/projects"
  cp -R "$project_dir" "$work_project_dir"
  cleanup() {
    rm -rf "$work_root"
  }
  trap cleanup EXIT
fi

if [ "$profile" = "robot" ] && [ -d "$solution_dir/components" ] && [ ! -e "$work_root/components" ]; then
  ln -s "$solution_dir/components" "$work_root/components"
fi

work_ap_defconfig="$work_project_dir/ap/config/${chip}_ap/${config_name}"
work_cp_defconfig="$work_project_dir/cp/config/${chip}/${config_name}"
cp "$work_ap_defconfig" "$work_root/ap_defconfig.orig"
cp "$work_cp_defconfig" "$work_root/cp_defconfig.orig"

# Per bk_avdk_smp/tools/build_tools/cmake/project.cmake:266-277:
# EXTRA_COMPONENTS_DIRS is only scanned when sub_sys == "ap", whereas
# ${PROJECT_DIR}/${sub_sys}/components is scanned for both "ap" and "cp".
mkdir -p "$work_project_dir/ap/components" "$work_project_dir/cp/components"
cp -R "$probe_comp_dir" "$work_project_dir/ap/components/bk_probe_comp"
cp -R "$probe_comp_dir" "$work_project_dir/cp/components/bk_probe_comp"

for side_cmake in "$work_project_dir/ap/CMakeLists.txt" "$work_project_dir/cp/CMakeLists.txt"; do
  if grep -q 'PRIV_REQUIRES' "$side_cmake"; then
    python3 - "$side_cmake" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
text = p.read_text(encoding="utf-8")
p.write_text(
    text.replace(
        "armino_component_register(",
        "list(APPEND priv_req bk_probe_comp)\narmino_component_register(",
        1,
    ),
    encoding="utf-8",
)
PY
  else
    python3 - "$side_cmake" <<'PY'
import pathlib, sys
p = pathlib.Path(sys.argv[1])
text = p.read_text(encoding="utf-8")
p.write_text(
    text.replace(
        "armino_component_register(",
        'list(APPEND priv_req bk_probe_comp)\narmino_component_register(PRIV_REQUIRES "${priv_req}" ',
        1,
    ),
    encoding="utf-8",
)
PY
  fi
done

check_symbol_in_side() {
  local side_build_dir="$1"
  local expect_present="$2"
  local side_name="$3"

  if [ ! -d "$side_build_dir" ]; then
    echo "ERROR: missing $side_name build directory: $side_build_dir" >&2
    exit 6
  fi

  local found_in_elf=0
  local found_in_any=0
  while IFS= read -r -d '' elf_file; do
      # Do not use grep -q here: with pipefail, grep's early exit sends SIGPIPE
      # to nm and makes a present symbol look absent.
      if "$nm_tool" "$elf_file" 2>/dev/null | grep "$probe_symbol" >/dev/null; then
      found_in_elf=1
      found_in_any=1
      break
    fi
  done < <(find "$side_build_dir" -name "*.elf" -print0)

  if [ "$found_in_any" -eq 0 ]; then
    while IFS= read -r -d '' obj_file; do
      if "$nm_tool" "$obj_file" 2>/dev/null | grep "$probe_symbol" >/dev/null; then
        found_in_any=1
        break
      fi
    done < <(find "$side_build_dir" \( -name "libbk_probe_comp.a" -o -name "*bk_probe_comp*.o" -o -name "*bk_probe_comp*.obj" \) -print0)
  fi

  if [ "$expect_present" -eq 1 ] && [ "$found_in_elf" -eq 0 ]; then
    echo "ERROR: symbol '$probe_symbol' missing in $side_name ELF under $side_build_dir when CONFIG_BK_OPEN_FRAMEWORK_PROBE=y" >&2
    exit 7
  fi
  if [ "$expect_present" -eq 0 ] && [ "$found_in_any" -eq 1 ]; then
    echo "ERROR: symbol '$probe_symbol' still present in $side_name build ($side_build_dir) when CONFIG_BK_OPEN_FRAMEWORK_PROBE=n" >&2
    exit 8
  fi
}

run_single_mode() {
  local mode="$1"
  local probe_line
  if [ "$mode" = "on" ]; then
    probe_line='CONFIG_BK_OPEN_FRAMEWORK_PROBE=y'
    expect_sym=1
  else
    probe_line='# CONFIG_BK_OPEN_FRAMEWORK_PROBE is not set'
    expect_sym=0
  fi

  for cfg_pair in "$work_root/ap_defconfig.orig:$work_ap_defconfig" "$work_root/cp_defconfig.orig:$work_cp_defconfig"; do
    local orig="${cfg_pair%%:*}"
    local dst="${cfg_pair#*:}"
    local tmp_cfg="${dst}.tmp"
    cp "$orig" "$tmp_cfg"
    printf '\n%s\n' "$probe_line" >> "$tmp_cfg"
    if [ ! -f "$dst" ] || ! cmp -s "$tmp_cfg" "$dst"; then
      mv "$tmp_cfg" "$dst"
    else
      rm -f "$tmp_cfg"
    fi
  done

  if [ "$clean_build" -eq 1 ]; then
    rm -rf "$build_dir"
  fi
  make -C "$sdk_dir" "$chip" PROJECT="$project_name" PROJECT_DIR="$work_project_dir"

  if [ ! -f "$artifact" ]; then
    echo "ERROR: [$mode] build completed without expected artifact: $artifact" >&2
    exit 6
  fi

  # Per tools/build_tools/build.sh, AP target is ${chip}_ap and CP target is ${chip}
  check_symbol_in_side "$build_dir/${chip}_ap" "$expect_sym" "AP (${chip}_ap)"
  check_symbol_in_side "$build_dir/${chip}" "$expect_sym" "CP (${chip})"
  printf '%s\n' "PASS: [$mode] AP/CP component probe, symbol check ($nm_tool), and $artifact verified"
}

if [ "$config_mode" = "both" ]; then
  run_single_mode "on"
  run_single_mode "off"
else
  run_single_mode "$config_mode"
fi

printf '%s\n' "PASS: AP/CP build, Kconfig on/off gating, and all-app.bin artifact verified for profile '$profile'"
