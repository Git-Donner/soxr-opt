#!/usr/bin/env python3
"""离线对比两份 soxr 源码。只读输入目录，无需 Git、编译器或第三方包。"""

import argparse
import difflib
import fnmatch
import json
import os
import re
from datetime import datetime
from html import escape
from io import StringIO
from pathlib import Path

# 放在 perf_test/ 中时，也允许用相邻的版本目录名作为参数。
SIBLINGS = Path(__file__).resolve().parent.parent
SKIP_DIRS = {
    ".git", ".hg", ".svn", ".idea", ".vscode", ".cache", "__pycache__",
    "node_modules", ".venv", "CMakeFiles", "Testing", "Release", "Debug",
    "RelWithDebInfo", "MinSizeRel", "_build", "build", "output",
}
SKIP_FILES = (
    ".git", ".env", ".env.*", "*.key", "*.pem", "*.log",
    "CMakeCache.txt", "cmake_install.cmake", "CTestTestfile.cmake",
    "install_manifest.txt", "compile_commands.json", ".ninja_*", "build.ninja",
    "*.so", "*.so.*", "*.a", "*.o", "*.obj", "*.dylib", "*.dll", "*.exe",
    "*.s32", "*.pyc", "*.bak", "*.swp", "*~", "*.gcno", "*.gcda",
)
# 只按变更行、相邻上下文或相关文件名标记。未命中的改动仍保留在完整报告中。
RULES = {
    "架构识别": r"aarch64|arm_?64|\barm\b|__arm|_M_ARM|armv[0-9]|(?:DEFINED|HAVE)_ARM|"
                r"ARM_(?:ARCH|NEON|FEATURE)|CMAKE_(?:(?:HOST_)?SYSTEM_PROCESSOR|C_COMPILER_TARGET)|"
                r"set_system_processor|HWCAP|ASIMD|getauxval|cpu_has_neon|AV_CPU_FLAG_NEON",
    "SIMD 分派": r"simd|neon|sve|cr(?:32|64)s|rate(?:32|64)s|SOXR_USE_|"
                 r"CORE_TYPE|WITH_CR|pffft|RDFT(?:32|64)S|cpu_has_|AV_CPU_FLAG",
    "编译选项": r"-(?:march|mcpu|mtune|mfpu|mfloat-abi|msve-vector-bits)=|"
                r"-f(?:no-)?(?:tree-vectorize|fast-math|unroll-loops|lto)\b|"
                r"CMAKE_C_FLAGS|COMPILE_(?:OPTIONS|FLAGS|DEFINITIONS)|check_c_source_compiles",
    "向量指令": r"\b(?:v[a-z0-9]+_[fsu][0-9]+|sv[a-z0-9]+_\w+|float(?:32|64)x\d+_t|"
                r"v(?:Mac|Mul|Add|Ldu?|StorSum)|fmla|fmls|fmadd)\b",
}
RULES = {label: re.compile(expr, re.I) for label, expr in RULES.items()}
GUARD = re.compile(r"#\s*(?:if|ifdef|ifndef|elif|define|undef)\b|"
                   r"\b(?:if|elseif|set|defined)\s*\(|getauxval|HWCAP_", re.I)
HOT_PATH = re.compile(
    r"FindSIMD|SetSystemProcessor|(?:^|/)(?:arm[-/]|dev(?:32|64)s|cr(?:32|64)s|"
    r"pffft|fft4g|poly-fir|half-fir|util-simd|cr-core|soxr-config)", re.I
)


def source_dir(value):
    path = Path(value).expanduser()
    if not path.is_dir() and not path.is_absolute():
        path = SIBLINGS / path
    if not path.is_dir():
        raise argparse.ArgumentTypeError("找不到源码目录 " + value)
    return path.resolve()


def reject_error(error):
    raise error  # 目录不可读时停止，防止把权限问题误报为删除。


def scan(root, excluded):
    result = {}

    def ignored(path):
        rel = path.relative_to(root).as_posix()
        return path.is_symlink() or any(
            fnmatch.fnmatchcase(rel, p) or fnmatch.fnmatchcase(path.name, p) for p in excluded
        )

    for current, dirs, files in os.walk(root, onerror=reject_error):
        folder = Path(current)
        dirs[:] = [d for d in dirs if d not in SKIP_DIRS and not ignored(folder / d)
                   and not d.startswith(("cmake-build-", "soxr_diff_"))
                   and not (folder / d / "CMakeCache.txt").is_file()]
        for name in files:
            path = folder / name
            if ignored(path) or not path.is_file() or any(fnmatch.fnmatchcase(name, p) for p in SKIP_FILES):
                continue
            if name == "Makefile" and path.read_bytes().startswith(b"# CMAKE generated"):
                continue
            if name == "soxr-config.h" and (folder / "CMakeCache.txt").exists():
                continue
            result[path.relative_to(root).as_posix()] = path
    if not any(re.search(r"\.(?:c|h|cc|cpp|hpp|s|asm|in|cmake)$|CMakeLists\.txt$", f, re.I)
               for f in result):
        raise ValueError(f"{root} 中没有找到源码或构建脚本。仅凭 .so 或 .a 无法还原源码修改。")
    return result


def classify(path, changed, context):
    labels = [tag for tag, regex in RULES.items() if regex.search(changed)]
    if not labels and any(regex.search(context) for regex in RULES.values()):
        labels = ["相关上下文"]
    if not labels and HOT_PATH.search(path):
        labels = ["相关文件"]
    return " / ".join(labels)


def guard_lines(path, rows):
    """优先列出被改过的 ARM 条件和检测宏，给出实际源码行号，不计上下文行。"""
    for sign, old_line, new_line, text in rows:
        if sign != " " and GUARD.search(text) and RULES["架构识别"].search(text):
            yield f"{sign} {path}:{old_line or new_line}  {text.strip()}"


def span(start, end):
    # Unified diff 使用从 1 开始的行号。纯插入/删除的空区间指向上一行。
    return f"{start + 1 if end > start else start},{end - start}"


def diff_path(path):
    # 使用 patch 能识别的双引号，避免路径在空格处被截断。
    return json.dumps(path, ensure_ascii=False) if re.search(r'[\s"\\]', path) else path


def hunks(path, old, new):
    matcher = difflib.SequenceMatcher(None, old, new, autojunk=False)
    for group in matcher.get_grouped_opcodes(3):
        rows = []
        for op, a0, a1, b0, b1 in group:
            if op == "equal":
                rows.extend((" ", i + 1, b0 + i - a0 + 1, old[i]) for i in range(a0, a1))
            else:
                rows.extend(("-", i + 1, "", old[i]) for i in range(a0, a1))
                rows.extend(("+", "", i + 1, new[i]) for i in range(b0, b1))
        header = f"@@ -{span(group[0][1], group[-1][2])} +{span(group[0][3], group[-1][4])} @@"
        edits = "\n".join(text for sign, _, _, text in rows if sign != " ")
        context = "".join(text for sign, _, _, text in rows if sign == " ")
        yield header, classify(path, edits, context), rows


def build_info(root):
    """单独提取生成配置。缓存中的请求值可能和最终头文件不同。"""
    release = root / "Release"
    result = {}
    config = release / "soxr-config.h"
    cache = release / "CMakeCache.txt"
    if config.is_file():
        for line in config.read_text(encoding="utf-8", errors="replace").splitlines():
            m = re.match(r"\s*#\s*define\s+(WITH_CR(?:32|64)S?|WITH_PFFFT|SOXR_ARM_SVE|"
                         r"AVUTIL_FOUND|AVCODEC_FOUND|WITH_DEV_TRACE)\s+(\S+)", line)
            if m:
                result["soxr-config.h / " + m[1]] = m[2]
    if cache.is_file():
        for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
            m = re.match(r"(HAVE_ARM64_(?:NEON|SVE)|SIMD(?:32|64)_(?:FOUND|C_FLAGS)|WITH_SVE|"
                         r"WITH_CR(?:32|64)S|WITH_PFFFT|CMAKE_SYSTEM_PROCESSOR|CMAKE_C_COMPILER_TARGET|"
                         r"CMAKE_C_FLAGS(?:_RELEASE)?):\w+=(.*)", line)
            if m:
                result["cache / " + m[1]] = m[2] or "(空)"
    return result


def build_summary(before, after):
    a, b = build_info(before), build_info(after)
    keys = sorted(a.keys() | b.keys(), key=lambda k: (k.startswith("cache"), k))
    lines = ["Release 构建配置（仅供核对，可能来自旧构建，不计入源码变更）"]
    if not keys:
        return lines + ["没有找到 Release 配置，已跳过。"]
    for key in keys:
        x, y = a.get(key, "未记录"), b.get(key, "未记录")
        lines.append(f"{'*' if x != y else ' '} {key:34} A={x}   B={y}")
    for side, values in (("A", a), ("B", b)):
        for name in ("WITH_CR32S", "WITH_CR64S", "WITH_PFFFT"):
            requested = values.get("cache / " + name, "").upper()
            if requested in ("ON", "1", "TRUE", "YES") and values.get("soxr-config.h / " + name) == "0":
                lines.append(f"注意 {side} 的 {name} 在缓存中开启，生成的 soxr-config.h 中却为 0。")
    return lines


def report_block(header, tags, rows):
    diff = [header + "\n"]
    html = [f'<section class="hunk" data-arm="{int(bool(tags))}">',
            f'<h3>{escape(header)}  {escape(tags)}</h3><div class="code"><table>']
    for sign, a, b, text in rows:
        diff.append(sign + text)
        if not text.endswith("\n"):
            diff.append("\n\\ No newline at end of file\n")
        color = {"+": "add", "-": "del", " ": "ctx"}[sign]
        code = escape(text.rstrip("\n"))
        html.append(f'<tr class="{color}"><td>{a}</td><td>{b}</td><td>{sign}</td><td>{code}</td></tr>')
    html.append("</table></div></section>")
    return "".join(diff), "".join(html)


PAGE = """<!doctype html>
<html lang="zh-CN"><meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>soxr 源码对比</title>
<style>
*{box-sizing:border-box}body{margin:0;background:#f3f6f9;color:#162b42;font:15px/1.6 system-ui,sans-serif}
main{max-width:1320px;margin:auto;padding:20px}h1{font-size:25px;margin:0}p{margin:5px 0}
nav,article,details{border:1px solid #d4dfe8;background:white;border-radius:9px;margin-top:14px;overflow:hidden}
nav{position:sticky;top:0;z-index:1;padding:12px;display:flex;gap:15px;flex-wrap:wrap;align-items:center}
input[type=search]{width:240px;padding:8px;border:1px solid #9daebf;border-radius:6px}
details{padding:10px 15px}summary{cursor:pointer}h2,h3{margin:0;padding:9px 14px;overflow-wrap:anywhere}
h2{font-size:15px;background:#19354f;color:white}h3{background:#e4effb;color:#215684;font-size:13px}
.code,pre{overflow:auto}table{width:100%;border-collapse:collapse;font:13px/1.6 monospace;tab-size:4}
td{white-space:pre;padding:0 8px}td:nth-child(-n+2){text-align:right;color:#586c7b;width:48px;border-right:1px solid #0001}
td:nth-child(-n+3){user-select:none}td:nth-child(3){width:24px}
.add{background:#dcf9e9;color:#075636}.del{background:#ffe4e2;color:#852b2c}
</style><main>
"""
FILTER = """<nav><input type="search" id="q" placeholder="按路径筛选" aria-label="按路径筛选">
<label><input type="checkbox" id="arm"> 仅看 ARM / SIMD 相关片段</label>
<span>左列为修复前行号，右列为修复后行号</span><strong id="count"></strong></nav>
"""
END = """</main><script>
const q=document.getElementById('q'),arm=document.getElementById('arm');
function filter(){
 let n=0;
 for(const file of document.querySelectorAll('article')){
  const blocks=[...file.querySelectorAll('.hunk')];
  for(const b of blocks) b.hidden=arm.checked && b.dataset.arm==='0';
  file.hidden=!file.dataset.path.toLowerCase().includes(q.value.toLowerCase()) ||
              (arm.checked && !blocks.some(b=>!b.hidden));
  if(!file.hidden) n++;
 }
 document.getElementById('count').textContent=n+' 个文件';
}
q.oninput=filter;arm.onchange=filter;filter();
</script></html>
"""


def compare(args):
    before, after = args.baseline, args.candidate
    if before == after:
        raise ValueError("修复前和修复后的目录相同。")
    a, b = scan(before, args.exclude), scan(after, args.exclude)
    summary, full, arm, pages, eol, guards = [], [], [], [], [], []
    focused = 0
    for name in sorted(a.keys() | b.keys()):
        left = a[name].read_bytes() if name in a else b""
        right = b[name].read_bytes() if name in b else b""
        status = "A" if name not in a else "D" if name not in b else "M"
        if status == "M" and left == right:
            continue
        if b"\0" in left or b"\0" in right or not (left or right):
            kind = "二进制文件" if left or right else "空文件"
            label = f"{status}  {name}  ({kind}，仅列出文件名)"
            summary.append(label)
            pages.append(f'<article data-path="{escape(name)}"><h2>{escape(label)}</h2></article>')
            continue
        left, right = left.replace(b"\r\n", b"\n"), right.replace(b"\r\n", b"\n")
        if status == "M" and left == right:
            eol.append(name)
            continue
        # 按 LF 分行，避免把 C 源码中的换页符误当成换行符。
        old, new = [StringIO(data.decode("utf-8", "backslashreplace")).readlines() for data in (left, right)]
        added = removed = 0
        sections, notes = [], []
        header = "--- " + (diff_path("a/" + name) if name in a else "/dev/null") + "\n"
        header += "+++ " + (diff_path("b/" + name) if name in b else "/dev/null") + "\n"
        for title, tags, rows in hunks(name, old, new):
            added += sum(s == "+" for s, *_ in rows)
            removed += sum(s == "-" for s, *_ in rows)
            diff, html = report_block(title, tags, rows)
            if not sections:
                full.append(header)
            full.append(diff)
            sections.append(html)
            if tags:
                guards.extend(guard_lines(name, rows))
                if not notes:
                    arm.append(header)
                arm.append(diff)
                notes.append(f"    {title}  {tags}")
        focused += bool(notes)
        label = f"{status}  {name}  +{added}  -{removed}"
        summary.append("\n".join([label] + notes))
        pages.append(f'<article data-path="{escape(name)}"><h2>{escape(label)}</h2>'
                     + "".join(sections) + "</article>")

    x, y = (before.name, after.name) if before.name != after.name else (before, after)
    title = f"A 修复前 {x}   →   B 修复后 {y}"
    totals = f"变更文件 {len(summary)} 个，其中 ARM / SIMD 相关候选 {focused} 个。"
    config = "\n".join(build_summary(before, after))
    intro = [title, totals, "候选依据变更行、文件名和上下文筛选，完整文本差异见 all.diff。",
             "文本统一按 LF 比较，跳过常见构建产物和符号链接，二进制文件与空文件只列名称。"]
    if eol:
        intro.append("忽略仅 CRLF/LF 不同的文件  " + ", ".join(eol))
    if guards:
        intro.extend(["", "ARM 架构判断相关改动（- 为修复前行号，+ 为修复后行号）"] + guards)
    intro.extend(["", "变更清单（A 新增，D 删除，M 修改）   @@ -旧起始行,行数 +新起始行,行数 @@"])
    overview = "\n".join(intro + summary + ["", config, ""])
    page = (PAGE + "<h1>soxr 源码对比</h1><p>" + escape(title) + "</p><p>" + escape(totals)
            + "</p><details><summary>展开架构判断、变更清单和 Release 构建配置</summary><pre>"
            + escape(overview) + "</pre></details>" + FILTER + "".join(pages) + END)

    out = args.output_dir / datetime.now().strftime("soxr_diff_%Y%m%d_%H%M%S_%f")
    out.mkdir(parents=True)
    for filename, text in (("summary.txt", overview), ("arm_neon.diff", "".join(arm)),
                           ("all.diff", "".join(full)), ("report.html", page)):
        (out / filename).write_text(text, encoding="utf-8")
    print(overview)
    print("报告目录", out.resolve())
    print("浏览器查看 report.html，终端查看 arm_neon.diff 或 all.diff。")


def main():
    parser = argparse.ArgumentParser(
        description=__doc__, epilog="示例  python3 %(prog)s --baseline soxr-v1 --candidate soxr-v2")
    parser.add_argument("--baseline", "--before", required=True, type=source_dir, help="修复前目录")
    parser.add_argument("--candidate", "--after", required=True, type=source_dir, help="修复后目录")
    parser.add_argument("--output-dir", type=Path, default=Path("./output"), help="报告父目录，默认 ./output/")
    parser.add_argument("--exclude", action="append", default=[], help="额外忽略的文件名或相对路径通配符，可重复")
    args = parser.parse_args()
    try:
        compare(args)
    except (OSError, ValueError) as error:
        parser.exit(1, f"比较失败：{error}\n")


if __name__ == "__main__":
    main()
