#!/usr/bin/env python3
"""Normalise C/C++ include blocks to the WCAS header layout.

The layout is defined in `.agents/AGENTS.md`:

    C headers
    <blank>
    C++ headers
    <blank>
    platform headers
    <blank>
    third-party headers
    <blank>
    WCAS public headers
    <blank>
    WCAS private headers

The script also enforces the C-header spelling rule:

* `<cstdint>` and friends become `<stdint.h>` and friends.
* `std::` qualifiers that only exist because a C++ C-header was used are
  removed (for example `std::uint32_t` -> `uint32_t`).
* `<stdint.h>` is inserted when fixed-width integer types are used but no
  include provides them.

Vendored dependencies are never touched: `dependencies/`,
`demos/game/third_party/` and `memory/archive/` are excluded by default.

Usage:
    python3 scripts/normalize_includes.py --check
    python3 scripts/normalize_includes.py --diff
    python3 scripts/normalize_includes.py --write
    python3 scripts/normalize_includes.py --write src include tests

With no paths, every C/C++ source or header in the repository is processed.
"""

from __future__ import annotations

import argparse
import difflib
import re
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parent.parent.parent

SOURCE_SUFFIXES = {".h", ".hpp", ".c", ".cc", ".cpp", ".cxx"}

DEFAULT_EXCLUDED_DIRS = {
    ".cache",
    ".clice",
    ".git",
    "build",
    "dependencies",
    "tmp",
}

DEFAULT_EXCLUDED_PATHS = {
    "demos/game/third_party",
    "memory/archive",
}

INCLUDE_RE = re.compile(r"^(\s*)#\s*include\s*([<\"])([^>\"]+)([>\"])(.*)$")
CONDITIONAL_OPEN_RE = re.compile(r"^\s*#\s*(?:if|ifdef|ifndef)\b")
CONDITIONAL_CLOSE_RE = re.compile(r"^\s*#\s*endif\b")
PREPROCESSOR_RE = re.compile(r"^\s*#\s*\w+")
COMMENT_LINE_RE = re.compile(r"^\s*(?://|/\*)")

# C++ C-headers and their C spelling.
CXX_TO_C_HEADER = {
    "cassert": "assert.h",
    "cctype": "ctype.h",
    "cerrno": "errno.h",
    "cfenv": "fenv.h",
    "cfloat": "float.h",
    "cinttypes": "inttypes.h",
    "ciso646": "iso646.h",
    "climits": "limits.h",
    "clocale": "locale.h",
    "cmath": "math.h",
    "csetjmp": "setjmp.h",
    "csignal": "signal.h",
    "cstdalign": "stdalign.h",
    "cstdarg": "stdarg.h",
    "cstdatomic": "stdatomic.h",
    "cstdbool": "stdbool.h",
    "cstddef": "stddef.h",
    "cstdint": "stdint.h",
    "cstdio": "stdio.h",
    "cstdlib": "stdlib.h",
    "cstring": "string.h",
    "ctgmath": "tgmath.h",
    "ctime": "time.h",
    "cuchar": "uchar.h",
    "cwchar": "wchar.h",
    "cwctype": "wctype.h",
}

# Symbols that C++ places in `std` only because of the C++ C-headers.  They are
# unqualified after the corresponding C header is used.
C_HEADER_SYMBOLS = {
    "assert.h": {"assert"},
    "ctype.h": {
        "isalnum",
        "isalpha",
        "isblank",
        "iscntrl",
        "isdigit",
        "isgraph",
        "islower",
        "isprint",
        "ispunct",
        "isspace",
        "isupper",
        "isxdigit",
        "tolower",
        "toupper",
    },
    "errno.h": {"errno"},
    "fenv.h": {
        "feclearexcept",
        "fegetenv",
        "fegetexceptflag",
        "fegetround",
        "feholdexcept",
        "feraiseexcept",
        "fesetenv",
        "fesetexceptflag",
        "fesetround",
        "fetestexcept",
        "feupdateenv",
        "fenv_t",
        "fexcept_t",
    },
    "float.h": set(),
    "inttypes.h": {
        "imaxdiv_t",
        "imaxabs",
        "imaxdiv",
        "strtoimax",
        "strtoumax",
        "wcstoimax",
        "wcstoumax",
    },
    "limits.h": set(),
    "locale.h": {
        "lconv",
        "localeconv",
        "setlocale",
        "LC_ALL",
        "LC_COLLATE",
        "LC_CTYPE",
        "LC_MONETARY",
        "LC_NUMERIC",
        "LC_TIME",
    },
    "math.h": {
        "abs",
        "acos",
        "acosh",
        "asin",
        "asinh",
        "atan",
        "atan2",
        "atanh",
        "cbrt",
        "ceil",
        "copysign",
        "cos",
        "cosh",
        "erf",
        "erfc",
        "exp",
        "exp2",
        "expm1",
        "fabs",
        "fdim",
        "floor",
        "fma",
        "fmax",
        "fmin",
        "fmod",
        "fpclassify",
        "frexp",
        "hypot",
        "ilogb",
        "isfinite",
        "isgreater",
        "isgreaterequal",
        "isinf",
        "isless",
        "islessequal",
        "islessgreater",
        "isnan",
        "isnormal",
        "isunordered",
        "ldexp",
        "lgamma",
        "llrint",
        "llround",
        "log",
        "log10",
        "log1p",
        "log2",
        "logb",
        "lrint",
        "lround",
        "modf",
        "nan",
        "nearbyint",
        "nextafter",
        "nexttoward",
        "pow",
        "remainder",
        "remquo",
        "rint",
        "round",
        "scalbln",
        "scalbn",
        "signbit",
        "sin",
        "sinh",
        "sqrt",
        "tan",
        "tanh",
        "tgamma",
        "trunc",
    },
    "setjmp.h": {"jmp_buf", "longjmp", "setjmp"},
    "signal.h": {
        "raise",
        "sig_atomic_t",
        "signal",
        "SIGABRT",
        "SIGFPE",
        "SIGILL",
        "SIGINT",
        "SIGSEGV",
        "SIGTERM",
    },
    "stdarg.h": {"va_list", "va_start", "va_arg", "va_end", "va_copy"},
    "stddef.h": {"max_align_t", "nullptr_t", "ptrdiff_t", "size_t"},
    "stdint.h": {
        "int8_t",
        "int16_t",
        "int32_t",
        "int64_t",
        "uint8_t",
        "uint16_t",
        "uint32_t",
        "uint64_t",
        "int_least8_t",
        "int_least16_t",
        "int_least32_t",
        "int_least64_t",
        "uint_least8_t",
        "uint_least16_t",
        "uint_least32_t",
        "uint_least64_t",
        "int_fast8_t",
        "int_fast16_t",
        "int_fast32_t",
        "int_fast64_t",
        "uint_fast8_t",
        "uint_fast16_t",
        "uint_fast32_t",
        "uint_fast64_t",
        "intptr_t",
        "uintptr_t",
        "intmax_t",
        "uintmax_t",
    },
    "stdio.h": {
        "FILE",
        "fclose",
        "fdopen",
        "feof",
        "ferror",
        "fflush",
        "fgetc",
        "fgetpos",
        "fgets",
        "fileno",
        "fopen",
        "fprintf",
        "fputc",
        "fputs",
        "fread",
        "freopen",
        "fscanf",
        "fseek",
        "fsetpos",
        "ftell",
        "fwrite",
        "getc",
        "getchar",
        "perror",
        "printf",
        "putc",
        "putchar",
        "puts",
        "remove",
        "rename",
        "rewind",
        "scanf",
        "setbuf",
        "setvbuf",
        "snprintf",
        "sprintf",
        "sscanf",
        "tmpfile",
        "tmpnam",
        "ungetc",
        "vfprintf",
        "vfscanf",
        "vprintf",
        "vscanf",
        "vsnprintf",
        "vsprintf",
        "vsscanf",
        "stderr",
        "stdin",
        "stdout",
        "EOF",
    },
    "stdlib.h": {
        "abort",
        "abs",
        "atexit",
        "atof",
        "atoi",
        "atol",
        "atoll",
        "bsearch",
        "calloc",
        "div",
        "div_t",
        "exit",
        "free",
        "getenv",
        "labs",
        "ldiv",
        "ldiv_t",
        "llabs",
        "lldiv",
        "lldiv_t",
        "malloc",
        "mblen",
        "mbstowcs",
        "mbtowc",
        "qsort",
        "rand",
        "realloc",
        "srand",
        "strtod",
        "strtof",
        "strtol",
        "strtold",
        "strtoll",
        "strtoul",
        "strtoull",
        "system",
        "wcstombs",
        "wctomb",
        "EXIT_FAILURE",
        "EXIT_SUCCESS",
        "RAND_MAX",
    },
    "string.h": {
        "memchr",
        "memcmp",
        "memcpy",
        "memmove",
        "memset",
        "strcat",
        "strchr",
        "strcmp",
        "strcoll",
        "strcpy",
        "strcspn",
        "strerror",
        "strlen",
        "strncat",
        "strncmp",
        "strncpy",
        "strpbrk",
        "strrchr",
        "strspn",
        "strstr",
        "strtok",
        "strxfrm",
    },
    "time.h": {
        "asctime",
        "clock",
        "clock_t",
        "ctime",
        "difftime",
        "gmtime",
        "localtime",
        "mktime",
        "strftime",
        "time",
        "time_t",
        "tm",
        "CLOCKS_PER_SEC",
    },
    "uchar.h": {"char16_t", "char32_t", "mbstate_t", "c16rtomb", "c32rtomb", "mbrtoc16", "mbrtoc32"},
    "wchar.h": {
        "mbstate_t",
        "wint_t",
        "wchar_t",
        "wcslen",
        "wcscmp",
        "wcscpy",
        "wcsncpy",
        "wmemcpy",
        "wmemset",
    },
    "wctype.h": {
        "iswalpha",
        "iswdigit",
        "iswspace",
        "towlower",
        "towupper",
        "wctype_t",
    },
}

C_HEADERS = {
    "assert.h",
    "complex.h",
    "ctype.h",
    "errno.h",
    "fenv.h",
    "float.h",
    "inttypes.h",
    "iso646.h",
    "limits.h",
    "locale.h",
    "math.h",
    "setjmp.h",
    "signal.h",
    "stdalign.h",
    "stdarg.h",
    "stdatomic.h",
    "stdbool.h",
    "stddef.h",
    "stdint.h",
    "stdio.h",
    "stdlib.h",
    "stdnoreturn.h",
    "string.h",
    "tgmath.h",
    "threads.h",
    "time.h",
    "uchar.h",
    "wchar.h",
    "wctype.h",
}

CXX_HEADERS = {
    "algorithm",
    "any",
    "array",
    "atomic",
    "barrier",
    "bit",
    "bitset",
    "cassert",
    "cctype",
    "cerrno",
    "cfenv",
    "cfloat",
    "charconv",
    "chrono",
    "cinttypes",
    "climits",
    "clocale",
    "cmath",
    "codecvt",
    "compare",
    "complex",
    "concepts",
    "condition_variable",
    "coroutine",
    "csetjmp",
    "csignal",
    "cstdarg",
    "cstddef",
    "cstdint",
    "cstdio",
    "cstdlib",
    "cstring",
    "ctime",
    "cuchar",
    "cwchar",
    "cwctype",
    "deque",
    "exception",
    "execution",
    "filesystem",
    "format",
    "forward_list",
    "fstream",
    "functional",
    "future",
    "initializer_list",
    "iomanip",
    "ios",
    "iosfwd",
    "iostream",
    "istream",
    "iterator",
    "latch",
    "limits",
    "list",
    "locale",
    "map",
    "memory",
    "memory_resource",
    "mutex",
    "new",
    "numbers",
    "numeric",
    "optional",
    "ostream",
    "queue",
    "random",
    "ranges",
    "ratio",
    "regex",
    "scoped_allocator",
    "semaphore",
    "set",
    "shared_mutex",
    "source_location",
    "span",
    "sstream",
    "stack",
    "stdexcept",
    "stop_token",
    "streambuf",
    "string",
    "string_view",
    "strstream",
    "syncstream",
    "system_error",
    "thread",
    "tuple",
    "type_traits",
    "typeindex",
    "typeinfo",
    "unordered_map",
    "unordered_set",
    "utility",
    "valarray",
    "variant",
    "vector",
    "version",
}

PLATFORM_NAMES = {
    "windows.h",
    "winsock2.h",
    "ws2tcpip.h",
    "windef.h",
    "winbase.h",
    "wingdi.h",
    "winuser.h",
    "winreg.h",
    "winerror.h",
    "synchapi.h",
    "unistd.h",
    "fcntl.h",
    "poll.h",
    "pthread.h",
    "dirent.h",
    "dlfcn.h",
    "sched.h",
    "semaphore.h",
    "syslog.h",
    "gbm.h",
    "liburing.h",
}

PLATFORM_PREFIXES = (
    "sys/",
    "linux/",
    "asm/",
    "asm-generic/",
    "net/",
    "netinet/",
    "arpa/",
    "mach/",
    "mach-o/",
    "X11/",
    "xcb/",
    "wayland-",
    "xkbcommon/",
    "drm/",
)

THIRD_PARTY_PREFIXES = (
    "SKL/",
    "boost/",
    "opencv2/",
    "fmt/",
    "SDL",
    "glm/",
    "vulkan/",
    "volk",
    "EGL/",
    "GL/",
    "GLES",
    "spdlog/",
    "nlohmann/",
    "gtest/",
    "catch2/",
    "libdrm/",
    "cuda",
    "zlib.h",
)

GROUPS = (
    "C headers",
    "C++ headers",
    "platform headers",
    "third-party headers",
    "WCAS public headers",
    "WCAS private headers",
)

GROUP_C = 0
GROUP_CXX = 1
GROUP_PLATFORM = 2
GROUP_THIRD_PARTY = 3
GROUP_PUBLIC = 4
GROUP_PRIVATE = 5

FIXED_WIDTH_RE = re.compile(
    r"\b(?:u?int(?:8|16|32|64)_t|u?int_(?:least|fast)(?:8|16|32|64)_t|"
    r"u?intptr_t|u?intmax_t)\b"
)


class Item:
    """One include directive, or one conditional block containing includes."""

    def __init__(self, lines: list[str], include: tuple[str, str] | None):
        self.lines = lines
        self.include = include
        self.group = GROUP_PRIVATE if include is None else classify(*include)
        self.order = 0

    @property
    def key(self) -> str:
        return self.include[1] if self.include else ""


def strip_line_ending(line: str) -> str:
    return line.rstrip("\r\n")


def include_of(line: str) -> tuple[str, str] | None:
    match = INCLUDE_RE.match(line)
    if match is None:
        return None
    return (match.group(2), match.group(3))


def convert_include_line(line: str) -> tuple[str, tuple[str, str] | None]:
    """Rewrite a C++ C-header include to its C spelling."""
    match = INCLUDE_RE.match(line)
    if match is None:
        return line, None
    bracket, path = match.group(2), match.group(3)
    if bracket == "<" and path in CXX_TO_C_HEADER:
        path = CXX_TO_C_HEADER[path]
        line = line[: match.start(3)] + path + line[match.end(3) :]
    return line, (bracket, path)


def classify(bracket: str, path: str) -> int:
    if path in C_HEADERS:
        return GROUP_C
    if path.startswith("SKL/WCAS/Private/"):
        return GROUP_PRIVATE
    if path.startswith("SKL/WCAS/"):
        return GROUP_PUBLIC
    if path.startswith(THIRD_PARTY_PREFIXES):
        return GROUP_THIRD_PARTY
    if path in PLATFORM_NAMES or path.startswith(PLATFORM_PREFIXES):
        return GROUP_PLATFORM
    if bracket == '"':
        # Relative project headers (tests, demos, tools) are implementation
        # headers, not public API.
        return GROUP_PRIVATE
    if path in CXX_HEADERS:
        return GROUP_CXX
    return GROUP_THIRD_PARTY


def block_is_include_only(lines: list[str]) -> bool:
    """True when every line is a preprocessor directive, include or comment."""
    in_block_comment = False
    for line in lines:
        stripped = strip_line_ending(line).strip()
        if not stripped:
            continue
        if in_block_comment:
            if "*/" in stripped:
                in_block_comment = False
            continue
        if stripped.startswith("//"):
            continue
        if stripped.startswith("/*"):
            if "*/" not in stripped[2:]:
                in_block_comment = True
            continue
        if stripped.startswith("#"):
            continue
        return False
    return True


def conditional_end(lines: list[str], start: int) -> tuple[int, bool]:
    depth = 0
    has_include = False
    in_block_comment = False
    index = start
    while index < len(lines):
        line = strip_line_ending(lines[index])
        stripped = line.strip()
        if in_block_comment:
            if "*/" in stripped:
                in_block_comment = False
            index += 1
            continue
        if stripped.startswith("/*"):
            if "*/" not in stripped[2:]:
                in_block_comment = True
            index += 1
            continue
        if CONDITIONAL_OPEN_RE.match(line):
            depth += 1
        elif CONDITIONAL_CLOSE_RE.match(line):
            depth -= 1
            if depth == 0:
                return index + 1, has_include
        if INCLUDE_RE.match(line):
            has_include = True
        index += 1
    return len(lines), has_include


def parse_block(lines: list[str], start: int) -> tuple[list[Item], int]:
    items: list[Item] = []
    pending: list[str] = []
    index = start
    end = start
    while index < len(lines):
        line = strip_line_ending(lines[index])
        if not line.strip():
            index += 1
            continue
        if line.lstrip().startswith("//") or line.lstrip().startswith("/*"):
            # Keep comments attached to the include that follows.
            pending.append(lines[index])
            index += 1
            continue
        direct = INCLUDE_RE.match(line)
        if direct is not None:
            converted, include = convert_include_line(lines[index])
            items.append(Item(pending + [converted], include))
            pending = []
            index += 1
            end = index
            continue
        if CONDITIONAL_OPEN_RE.match(line):
            stop, has_include = conditional_end(lines, index)
            if not has_include or not block_is_include_only(lines[index:stop]):
                break
            block = [convert_line_in_conditional(value) for value in lines[index:stop]]
            block_include = first_include(block)
            items.append(Item(pending + block, block_include))
            pending = []
            index = stop
            end = index
            continue
        if line.lstrip().startswith("#"):
            # #define / #undef / #pragma immediately before an include belongs
            # to that include (for example VOLK_IMPLEMENTATION).
            pending.append(lines[index])
            index += 1
            continue
        break
    return items, end


def convert_line_in_conditional(line: str) -> str:
    converted, _ = convert_include_line(line)
    return converted


def first_include(lines: list[str]) -> tuple[str, str] | None:
    for line in lines:
        include = include_of(strip_line_ending(line))
        if include is not None:
            return include
    return None


def has_include(parsed: list[tuple[str, str]], bracket: str, path: str) -> bool:
    return any(existing == (bracket, path) for existing in parsed)


def normalize_file(path: Path) -> tuple[str, str] | None:
    """Return (old, new) when the file changes."""
    with path.open("r", encoding="utf-8", newline="") as source:
        original = source.read()
    eol = "\r\n" if "\r\n" in original else "\n"
    lines = original.splitlines()
    final_newline = original.endswith(("\n", "\r"))

    start = None
    for index, line in enumerate(lines):
        if INCLUDE_RE.match(line):
            start = index
            break
    if start is None:
        return None

    items, end = parse_block(lines, start)
    if not items:
        return None

    # Unqualify C library symbols and ensure <stdint.h> when fixed-width types
    # are used.  Both operations only apply to files that have an include block.
    converted = {
        include[1]
        for item in items
        for line in item.lines
        if (include := include_of(strip_line_ending(line))) is not None
    }
    symbols: set[str] = set()
    for c_header in converted:
        symbols.update(C_HEADER_SYMBOLS.get(c_header, set()))

    body = "\n".join(line for line in lines[:start])
    tail = "\n".join(lines[end:])
    all_text = body + "\n" + tail
    needs_stdint = FIXED_WIDTH_RE.search(all_text) is not None

    if needs_stdint:
        stdint_items = [item for item in items if item.include == ("<", "stdint.h")]
        if not stdint_items:
            items.append(Item(["#include <stdint.h>"], ("<", "stdint.h")))
        symbols.update(C_HEADER_SYMBOLS["stdint.h"])

    # Remove duplicates created by the C++ -> C rewrite, preserving the first.
    seen: set[tuple[str, str]] = set()
    unique: list[Item] = []
    for item in items:
        if item.include is not None and item.include in seen:
            continue
        if item.include is not None:
            seen.add(item.include)
        item.order = len(unique)
        unique.append(item)
    items = unique

    grouped: list[list[Item]] = [[] for _ in GROUPS]
    for item in items:
        grouped[item.group].append(item)

    output: list[str] = []
    for group in grouped:
        if not group:
            continue
        if output:
            output.append("")
        output.extend(line for line in (value for item in group for value in item.lines))

    # Keep exactly one blank line between the include block and the code.
    next_index = end
    while next_index < len(lines) and not lines[next_index].strip():
        next_index += 1

    trailing: list[str] = []
    if next_index < len(lines):
        output.append("")
        trailing = lines[next_index:]

    new_lines = lines[:start] + output + trailing

    def render(value: list[str]) -> str:
        text = eol.join(value)
        if final_newline:
            text += eol
        return text

    def unqualify(text: str) -> str:
        if not symbols:
            return text
        pattern = re.compile(
            r"\bstd::(" + "|".join(re.escape(name) for name in sorted(symbols, key=len, reverse=True)) + r")\b"
        )
        return pattern.sub(r"\1", text)

    new_text = unqualify(render(new_lines))
    old_text = original
    if new_text == old_text:
        return None
    return old_text, new_text


def iter_files(paths: list[Path]) -> list[Path]:
    files: list[Path] = []
    for path in paths:
        path = path.resolve()
        if path.is_file():
            if path.suffix in SOURCE_SUFFIXES:
                files.append(path)
            continue
        for candidate in sorted(path.rglob("*")):
            relative = candidate.relative_to(REPO_ROOT)
            relative_text = str(relative)
            if any(part in DEFAULT_EXCLUDED_DIRS for part in relative.parts):
                continue
            if any(
                relative_text == excluded or relative_text.startswith(excluded + "/")
                for excluded in DEFAULT_EXCLUDED_PATHS
            ):
                continue
            if candidate.suffix in SOURCE_SUFFIXES:
                files.append(candidate)
    return sorted(set(files))


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--check", action="store_true", help="report files that need changes; do not write")
    mode.add_argument("--diff", action="store_true", help="show a unified diff; do not write")
    mode.add_argument("--write", action="store_true", help="rewrite files in place")
    parser.add_argument("--headers-only", action="store_true", help="only process .h and .hpp files")
    parser.add_argument("paths", nargs="*", type=Path, help="files or directories (default: repository root)")
    args = parser.parse_args(argv)

    paths = args.paths or [REPO_ROOT]
    files = iter_files(paths)
    if args.headers_only:
        files = [path for path in files if path.suffix in {".h", ".hpp"}]

    changed = 0
    for path in files:
        result = normalize_file(path)
        if result is None:
            continue
        changed += 1
        old_text, new_text = result
        relative = path.relative_to(REPO_ROOT)
        if args.diff:
            sys.stdout.writelines(
                difflib.unified_diff(
                    old_text.splitlines(keepends=True),
                    new_text.splitlines(keepends=True),
                    fromfile=f"a/{relative}",
                    tofile=f"b/{relative}",
                )
            )
        elif args.write:
            with path.open("w", encoding="utf-8", newline="") as destination:
                destination.write(new_text)
        else:
            print(relative)

    verb = "changed" if args.write else "would change"
    if not args.diff:
        print(f"{changed} file(s) {verb}; {len(files)} checked")
    return 1 if args.check and changed else 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
