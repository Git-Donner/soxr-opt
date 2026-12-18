#!/usr/bin/env bash
# 目录布局：<根目录>/{soxr-v1,soxr-v2,perf_test/compare.sh}
# 两个版本均保留 Release/。也支持用 sh perf_test/compare.sh 启动。
if [ -z "${BASH_VERSION:-}" ]; then exec bash "$0" "$@"; fi
set -euo pipefail
export LC_ALL=C

# 每行一组 "输入采样率 输出采样率"。按这里的顺序执行并汇总。
CASES=(
    "48000 16000"
    "44100 16000"
    "24000 16000"
    "8000 16000"
    "32000 16000"
    "44100 48000"
    "22050 48000"
    "192000 44100"
    "44100 192000"
    "44100 65537"
    "65537 44100"
    "96000 44100"
)

usage() {
    cat <<'HELP'
用法
  bash perf_test/compare.sh --baseline 版本A --candidate 版本B --mode cr32|cr64 --cpu 编号
                            [--pairs 次数] [--output-dir 目录]

  --baseline     基准版本的目录名，与 perf_test 同级
  --candidate    待测版本的目录名，与 perf_test 同级
  --mode         cr32 为单声道 FP32 / HQ，cr64 为单声道 FP64 / VHQ
  --cpu          绑定的单个逻辑 CPU 编号，从 0 开始
  --pairs        全部用例的重复次数，默认 1
  --output-dir   日志目录，默认 ./output/，相对路径从启动时的工作目录计算

示例
  bash perf_test/compare.sh --baseline soxr-v1 --candidate soxr-v2 --mode cr32 --cpu 1 --pairs 6
HELP
}

die() {
    printf '错误：%s\n' "$*" >&2
    exit 1
}

parse_args() {
    while (($#)); do
        case $1 in
            -h|--help) usage; exit 0 ;;
            --baseline|--candidate|--mode|--cpu|--pairs|--output-dir)
                [[ -n ${2:-} && ${2:-} != --* ]] || die "$1 缺少参数值"
                ;;
            *) die "未知参数 $1，请用 --help 查看用法" ;;
        esac
        case $1 in
            --baseline)   baseline=$2 ;;
            --candidate)  candidate=$2 ;;
            --mode)       mode=$2 ;;
            --cpu)        cpu=$2 ;;
            --pairs)      pairs=$2 ;;
            --output-dir) output_dir=$2 ;;
        esac
        shift 2
    done
}

# 同一套库搜索路径用于 ldd 和正式测试，避免从另一份构建或系统目录加载 soxr。
with_release() {
    local release=$1
    shift
    LD_LIBRARY_PATH="$release/src${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$@"
}

check_release() {
    local label=$1 release=$2 exe="$2/tests/throughput"
    local deps soname arrow path
    [[ -f $exe && -x $exe ]] || die "$label 找不到可执行文件 $exe"
    printf '%s throughput = %s\n' "$label" "$exe"

    # 若 soxr 为静态链接，ldd 中没有 libsoxr.so 条目。
    if ! deps=$(with_release "$release" ldd "$exe" 2>&1); then
        [[ $deps == *"not a dynamic executable"* ]] || die "$label ldd 失败，$deps"
        return
    fi
    [[ $deps != *"=> not found"* ]] || die "$label 缺少动态库，$deps"
    while read -r soname arrow path; do
        [[ $soname == libsoxr.so* && $arrow == '=>' ]] || continue
        path=${path% (0x*)}   # 去掉 ldd 末尾的地址，保留路径中的空格
        [[ $path -ef "$release/src/$soname" ]] ||
            die "$label 加载了 $path，期望 $release/src/$soname"
        printf '%s libsoxr    = %s\n' "$label" "$path"
        return
    done <<< "$deps"
}

# throughput 用 stderr 输出 "(cr32s) 77.20 Ms/s" 或 "(cr32 ) 77.20 Ms/s"。
# 只向调用者返回数值，出错时保留原始输出，禁止用异常样本计算提升率。
measure() {
    local label=$1 release=$2 input=$3 output=$4
    local raw engine rate
    local pattern='\(([[:alnum:]]+)[[:space:]]*\)[[:space:]]+([0-9]+([.][0-9]+)?)[[:space:]]*Ms/s[[:space:]]*$'

    if ! raw=$(with_release "$release" taskset -c "$cpu" "$release/tests/throughput" \
        "$input" "$output" "${mode_args[@]}" 2>&1); then
        die "$label [$input,$output] 运行失败，$raw"
    fi
    [[ $raw =~ $pattern ]] || die "$label [$input,$output] 无法解析输出，$raw"
    engine=${BASH_REMATCH[1]}
    rate=${BASH_REMATCH[2]}
    [[ $engine == "$mode" || $engine == "${mode}s" ]] ||
        die "$label [$input,$output] 期望 $mode 或 ${mode}s，实际为 $engine"
    [[ $rate == *[1-9]* ]] || die "$label [$input,$output] 吞吐率为零，$raw"
    printf '%s\n' "$rate"
}

# 每行记录用例序号、采样率组合、A、B。用序号保持原始顺序，允许重复用例。
summarize() {
    awk -v mode="$mode" -v cases="${#CASES[@]}" -v pairs="$pairs" '
    {
        i = $1
        name[i] = $2
        count[i]++
        # throughput 输出两位小数。用 0.01 Ms/s 为单位做整数累加。
        sum_a[i] += int($3 * 100 + 0.5)
        sum_b[i] += int($4 * 100 + 0.5)

        # interval 的两个端点取自每一对实测值。
        delta = ($4 - $3) / $3 * 100
        if (count[i] == 1 || delta < low[i])  low[i] = delta
        if (count[i] == 1 || delta > high[i]) high[i] = delta
    }
    END {
        for (i = 0; i < cases; i++) {
            if (count[i] != pairs) {
                printf "错误：第 %d 个用例的样本数量不完整\n", i + 1
                exit 1
            }
        }
        row = "| %-12s | %-4s | %13s | %13s | %9s | %21s |\n"
        rule = "+--------------+------+---------------+---------------+-----------+-----------------------+"
        print rule
        printf row, "case", "mode", "A mean (Ms/s)", "B mean (Ms/s)", "speedup", "interval"
        print rule
        for (i = 0; i < cases; i++) {
            # 同一单位下先用未舍入的均值计算 speedup，展示时再换回 Ms/s。
            a = sum_a[i] / count[i]
            b = sum_b[i] / count[i]
            speedup = (b - a) / a * 100
            interval = sprintf("[%.2f%%, %.2f%%]", low[i], high[i])
            printf row, name[i], mode, sprintf("%.2f", int(a + 0.5) / 100),
                   sprintf("%.2f", int(b + 0.5) / 100), sprintf("%.2f%%", speedup), interval
        }
        print rule
    }'
}

run_benchmark() {
    local name pair i input output a b
    local -a mode_args results=()
    printf '命令：'
    printf ' %q' "$0" "$@"
    printf '\n--baseline (A) = %s\n--candidate (B) = %s\n' "$baseline" "$candidate"
    printf '%s\n' "--mode = $mode" "--cpu = $cpu" "--pairs = $pairs" "--output-dir = $output_dir"
    printf '日志 = %s\n' "$log_file"

    for name in baseline candidate mode cpu; do
        [[ -n ${!name} ]] || die "必须指定 --$name，请用 --help 查看用法"
    done
    for name in "$baseline" "$candidate"; do
        [[ $name != */* && $name != . && $name != .. && $name != *:* ]] ||
            die "请使用与 perf_test 同级的版本目录名，收到 $name"
    done
    [[ $cpu =~ ^[0-9]+$ ]] || die "--cpu 应为单个非负整数"
    [[ $pairs =~ ^[1-9][0-9]*$ ]] && [ "$pairs" -gt 0 ] || die "--pairs 应为正整数"
    case $mode in
        cr32) mode_args=(1 0 0 4) ;;  # 单声道，FP32 输入输出，HQ
        cr64) mode_args=(1 1 1 6) ;;  # 单声道，FP64 输入输出，VHQ
        *) die "--mode 仅支持 cr32 或 cr64" ;;
    esac
    ((${#CASES[@]})) || die "CASES 不能为空"
    for i in "${!CASES[@]}"; do
        [[ ${CASES[i]} =~ ^[1-9][0-9]*[[:space:]]+[1-9][0-9]*$ ]] ||
            die "第 $((i + 1)) 个用例无效，${CASES[i]}"
    done

    local release_a="$root/$baseline/Release" release_b="$root/$candidate/Release"
    taskset -c "$cpu" true || die "无法绑定 CPU $cpu"
    check_release A "$release_a"
    check_release B "$release_b"
    printf 'throughput <in> <out> %s\n\n' "${mode_args[*]}"

    # 固定执行顺序：每轮跑完整个列表，每个用例先 A 后 B。
    for ((pair = 1; pair <= pairs; pair++)); do
        for i in "${!CASES[@]}"; do
            read -r input output <<< "${CASES[i]}"
            a=$(measure A "$release_a" "$input" "$output")
            b=$(measure B "$release_b" "$input" "$output")
            printf 'pair %d/%d-%d/%d-[%s,%s]: A: %sMs/s, B: %sMs/s\n' \
                "$pair" "$pairs" "$((i + 1))" "${#CASES[@]}" "$input" "$output" "$a" "$b"
            results+=("$i $input,$output $a $b")
        done
    done
    printf '\n'
    printf '%s\n' "${results[@]}" | summarize
}

baseline='' candidate='' mode='' cpu=''
pairs=1
output_dir=./output/
parse_args "$@"
root=$(CDPATH='' cd -- "$(dirname -- "$0")/.." && pwd -P)

mkdir -p -- "$output_dir"
log_file="${output_dir%/}/$(date +%Y%m%d_%H%M%S).txt"
# 同一秒内重复启动也不覆盖已有日志。
if ! (set -C; : > "$log_file") 2>/dev/null; then
    log_file="${output_dir%/}/$(date +%Y%m%d_%H%M%S%N).txt"
    (set -C; : > "$log_file")
fi
run_benchmark "$@" 2>&1 | tee -a -- "$log_file"
