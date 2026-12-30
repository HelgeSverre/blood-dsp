#!/usr/bin/env python3
"""
Blood DSP — Layer-4 Real-Time Safety Static Linter

Audits pure DSP/plugin packages (`packages/blood_dsp_core`, `examples/gain`, etc.)
for patterns that Blood 0.0.26's `needs {}` does not yet reject statically:
  1. Qualified blocking sync primitives (`std.sync.Mutex`, `std.sync.Channel`,
     `std.sync.Barrier`, `std.sync.Latch`, `std.sync.WaitFlag`) — never bare
     identifiers like `struct Channel` or `ChannelStrip`.
  2. RT-forbidden `std.hot.box_retire` (calls `_free` on calling thread!).
  3. Heap allocations inside RT / per-sample audio functions (`@budget(max_heap_allocs: 0)`
     or functions named `process`, `process_sample`, `process_block`, `process_stereo`,
     `render_stereo`, `tick`, `step`), including `Vec.new`, `Vec.with_capacity`,
     `Vec.filled`, `Vec`/`str` `.push(`, `Box.new`, `std.hot.box_new`,
     `std.hot.try_box_new`, and string interpolation (`${...}` / `$ident`).
  4. Nested `.Claimed((...))` tuple pattern on `try_box_lease` (allocates 2x/call in 0.0.26!).
  5. Missing `caps: []` or unauthorized `ffi:` block in pure packages.
"""

from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
import re
import sys

ROOT = Path(__file__).resolve().parent.parent

PURE_PACKAGES = [
    ROOT / "packages" / "blood_dsp_core",
    ROOT / "packages" / "blood_dsp_params",
    ROOT / "packages" / "blood_dsp_midi",
    ROOT / "packages" / "blood_dsp_synth",
    ROOT / "packages" / "blood_dsp_plugin",
    ROOT / "packages" / "blood_dsp_ui",
    ROOT / "packages" / "blood_dsp_ui_cpu",
    ROOT / "packages" / "blood_dsp_ui_gpu",
    ROOT / "examples" / "gain",
    ROOT / "examples" / "reverberb",
    ROOT / "examples" / "pathogen_fx",
    ROOT / "examples" / "pathogen_arp",
    ROOT / "examples" / "nineohnine",
    ROOT / "examples" / "spectral_afterimage",
    ROOT / "examples" / "awakth",
    ROOT / "examples" / "jt4000_editor",
    ROOT / "examples" / "bloody",
    ROOT / "examples" / "rack",
]

ALL_SOURCE_DIRS = [
    ROOT / "packages",
    ROOT / "examples",
]

FORBIDDEN_IN_PURE_DSP = [
    (
        re.compile(r"\bstd\.sync\.Mutex\b|\buse\s+std\.sync\.\{[^}]*\bMutex\b"),
        "Blocking std.sync.Mutex is forbidden in pure DSP packages",
    ),
    (
        re.compile(r"\bstd\.sync\.Channel\b|\buse\s+std\.sync\.\{[^}]*\bChannel\b"),
        "Blocking std.sync.Channel is forbidden in pure DSP packages",
    ),
    (
        re.compile(
            r"\bstd\.sync\.(Barrier|Latch|WaitFlag)\b"
            r"|\buse\s+std\.sync\.\{[^}]*\b(Barrier|Latch|WaitFlag)\b"
        ),
        "Blocking sync primitive is forbidden in pure DSP packages",
    ),
    (
        re.compile(r"\bbox_retire\b"),
        "std.hot.box_retire calls _free on the calling thread; use reusable slots + ReaperCap",
    ),
    (
        re.compile(r"@export\s*\("),
        "@export is forbidden in pure caps: [] packages (must live in FFI entry package)",
    ),
]

FORBIDDEN_EVERYWHERE = [
    (
        re.compile(r"\.Claimed\s*\(\s*\("),
        "Nested .Claimed((a, b)) allocates 2x/call in Blood 0.0.26; use .Claimed(pair) => let (a, b) = move pair or try_box_ticket -> box_open",
    ),
]

RT_FUNC_NAMES = (
    "process",
    "process_sample",
    "process_block",
    "process_stereo",
    "render_stereo",
    "tick",
    "step",
)

RT_FN_DECL_RE = re.compile(
    r"\bfn\s+(?:(?P<recv>[A-Za-z_][A-Za-z0-9_]*)\.)?"
    r"(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*(?:<[^>]*>)?\s*\("
)

BUDGET_ZERO_RE = re.compile(r"@budget\s*\([^)]*\bmax_heap_allocs\s*:\s*0\b")
ALLOW_ALLOC_RE = re.compile(r"lint-rt\s*:\s*allow-alloc\b")

# Heap allocation patterns checked inside RT function bodies (on comment/string-stripped code).
RT_ALLOC_PATTERNS = [
    (re.compile(r"\bVec\.new\b"), "Heap allocation `Vec.new` is forbidden inside RT audio functions"),
    (re.compile(r"\bVec\.with_capacity\b"), "Heap allocation `Vec.with_capacity` is forbidden inside RT audio functions"),
    (re.compile(r"\bVec\.filled\b"), "Heap allocation `Vec.filled` is forbidden inside RT audio functions"),
    (re.compile(r"\bBox\.new\b"), "Heap allocation `Box.new` is forbidden inside RT audio functions"),
    (re.compile(r"\bstd\.hot\.box_new\b"), "Heap allocation `std.hot.box_new` is forbidden inside RT audio functions"),
    (re.compile(r"\bstd\.hot\.try_box_new(?:_shared)?\b"), "Heap allocation `std.hot.try_box_new` is forbidden inside RT audio functions"),
]

PUSH_CALL_RE = re.compile(r"\.\s*push\s*\(")

# Non-allocating fixed-capacity ring-buffer / accumulator types whose `.push(...)`
# method writes into pre-allocated storage without heap allocation.
NON_ALLOC_PUSH_TYPES = frozenset({
    "DelayLine",
    "Pow2DelayLine",
    "SincResampler",
    "ScrollAccumulator",
})

# Matches unescaped Blood string interpolation `${...}` or `$ident` (ignoring `$$` escapes).
STRING_INTERP_RE = re.compile(r"(?<!\$)(?:\$\$)*(?:\$\{|\$[A-Za-z_][A-Za-z0-9_]*)")

STRUCT_DECL_RE = re.compile(r"\bstruct\s+(?P<name>[A-Za-z_][A-Za-z0-9_]*)\b")
FIELD_DECL_RE = re.compile(
    r"(?:^|[;,{])\s*(?:pub\s+|priv\s+)?(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*:\s*"
    r"(?P<ty>(?:[A-Za-z_][A-Za-z0-9_.]*(?:<[^>{};,]*>)?|\[[^\[\]]*\]))"
)
PARAM_DECL_RE = re.compile(
    r"(?:mut\s+|move\s+|view\s+)?(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*:\s*"
    r"(?P<ty>(?:[A-Za-z_][A-Za-z0-9_.]*(?:<[^>()]*>)?|\[[^\[\]]*\]))"
)
LET_TYPED_RE = re.compile(
    r"\blet\s+(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*:\s*(?P<ty>[^=\n;]+?)\s*="
)
LET_CTOR_RE = re.compile(
    r"\blet\s+(?P<name>[A-Za-z_][A-Za-z0-9_]*)\s*=\s*"
    r"(?P<ty>[A-Za-z_][A-Za-z0-9_.]*)\.(?:new|with_capacity|filled|from_[A-Za-z0-9_]*)\b"
)


@dataclass
class LexState:
    in_block_comment: bool = False
    in_triple_str: bool = False


@dataclass
class ScannedLine:
    code: str
    interp_strings: list[tuple[int, str]]
    allow_alloc: bool


def _match_char_literal(line: str, start: int) -> int | None:
    """Return end index (exclusive) if `line[start]` starts an ASCII char literal, else None."""
    n = len(line)
    if start + 2 >= n or line[start] != "'":
        return None
    if line[start + 1] == "\\":
        # Escaped char: '\n', '\'', '\\', '\0', '\xNN'
        if start + 3 < n and line[start + 3] == "'":
            return start + 4
        if start + 5 < n and line[start + 2] == "x" and line[start + 5] == "'":
            return start + 6
        return None
    if line[start + 1] != "'" and line[start + 2] == "'":
        return start + 3
    return None


def scan_line(line: str, state: LexState) -> ScannedLine:
    """
    Strip `//` line comments, `/* ... */` (including multi-line) block comments,
    char literals, and string literals from `line`, preserving column alignment
    via space padding and returning any non-raw, non-byte string literal contents
    with their starting column so interpolation can be checked before stripping.
    """
    out: list[str] = []
    interp_strings: list[tuple[int, str]] = []
    allow_alloc = False
    i = 0
    n = len(line)

    while i < n:
        if state.in_block_comment:
            end_idx = line.find("*/", i)
            if end_idx == -1:
                comment_chunk = line[i:]
                if ALLOW_ALLOC_RE.search(comment_chunk):
                    allow_alloc = True
                out.append(" " * (n - i))
                i = n
            else:
                comment_chunk = line[i:end_idx]
                if ALLOW_ALLOC_RE.search(comment_chunk):
                    allow_alloc = True
                out.append(" " * (end_idx + 2 - i))
                i = end_idx + 2
                state.in_block_comment = False
            continue

        if state.in_triple_str:
            str_start = i
            buf: list[str] = []
            while i < n:
                if line[i : i + 3] == '"""':
                    interp_strings.append((str_start, "".join(buf)))
                    out.append(" " * (i + 3 - str_start))
                    i += 3
                    state.in_triple_str = False
                    break
                if line[i] == "\\" and i + 1 < n:
                    buf.append(line[i : i + 2])
                    i += 2
                    continue
                buf.append(line[i])
                i += 1
            else:
                interp_strings.append((str_start, "".join(buf)))
                out.append(" " * (n - str_start))
            continue

        ch = line[i]
        nxt = line[i + 1] if i + 1 < n else ""

        # Single-line comment `//`
        if ch == "/" and nxt == "/":
            if ALLOW_ALLOC_RE.search(line[i + 2 :]):
                allow_alloc = True
            out.append(" " * (n - i))
            break

        # Block comment `/* ... */`
        if ch == "/" and nxt == "*":
            state.in_block_comment = True
            out.append("  ")
            i += 2
            continue

        # Raw strings: r"...", r#"..."#, r##"..."##
        if ch == "r" and (i == 0 or not (line[i - 1].isalnum() or line[i - 1] == "_")):
            j = i + 1
            while j < n and line[j] == "#":
                j += 1
            if j < n and line[j] == '"':
                hashes = j - (i + 1)
                close_tok = '"' + ("#" * hashes)
                end_idx = line.find(close_tok, j + 1)
                if end_idx == -1:
                    out.append(" " * (n - i))
                    i = n
                else:
                    end_pos = end_idx + len(close_tok)
                    out.append(" " * (end_pos - i))
                    i = end_pos
                continue

        # Byte string literals: b"..." (no `$` interpolation)
        if ch == "b" and nxt == '"' and (i == 0 or not (line[i - 1].isalnum() or line[i - 1] == "_")):
            j = i + 2
            while j < n:
                if line[j] == "\\" and j + 1 < n:
                    j += 2
                    continue
                if line[j] == '"':
                    j += 1
                    break
                j += 1
            out.append(" " * (j - i))
            i = j
            continue

        # Triple-quoted block strings: """...""" (interpolates)
        if line[i : i + 3] == '"""':
            state.in_triple_str = True
            out.append("   ")
            i += 3
            continue

        # Standard double-quoted string literal: "..." (interpolates)
        if ch == '"':
            str_col = i
            j = i + 1
            buf = []
            while j < n:
                if line[j] == "\\" and j + 1 < n:
                    buf.append(line[j : j + 2])
                    j += 2
                    continue
                if line[j] == '"':
                    j += 1
                    break
                buf.append(line[j])
                j += 1
            interp_strings.append((str_col, "".join(buf)))
            out.append(" " * (j - i))
            i = j
            continue

        # Character literal: 'x', '\n', '\'', '\"'
        if ch == "'":
            end_pos = _match_char_literal(line, i)
            if end_pos is not None:
                out.append(" " * (end_pos - i))
                i = end_pos
                continue

        out.append(ch)
        i += 1

    return ScannedLine(code="".join(out), interp_strings=interp_strings, allow_alloc=allow_alloc)


def strip_comments_and_strings(line: str, state: LexState | None = None) -> str:
    """Strip comments, strings, and char literals from a single line (or across lines with `state`)."""
    st = state if state is not None else LexState()
    return scan_line(line, st).code


def collect_struct_fields(
    text: str,
    file_key: str,
    local_fields: dict[tuple[str, str], dict[str, str]],
    global_fields: dict[str, dict[str, str]],
) -> None:
    """Collect `struct Name { field: Type }` declarations to distinguish non-allocating ring `.push`."""
    state = LexState()
    current_struct: str | None = None
    brace_depth = 0
    seen_open = False

    for raw in text.splitlines():
        code = scan_line(raw, state).code
        if current_struct is None:
            m = STRUCT_DECL_RE.search(code)
            if m:
                current_struct = m.group("name")
                brace_depth = 0
                seen_open = False
                local_fields.setdefault((file_key, current_struct), {})
                global_fields.setdefault(current_struct, {})
                rest = code[m.end() :]
            else:
                continue
        else:
            rest = code

        # Extract the slice of `rest` that lies at struct body brace_depth == 1
        body_start: int | None = 0 if (seen_open and brace_depth == 1) else None
        body_end: int = len(rest)
        closed = False
        for idx, ch in enumerate(rest):
            if ch == "{":
                brace_depth += 1
                seen_open = True
                if brace_depth == 1 and body_start is None:
                    body_start = idx + 1
            elif ch == "}":
                if brace_depth == 1 and body_start is not None:
                    body_end = idx
                brace_depth -= 1
                if seen_open and brace_depth <= 0:
                    closed = True
                    break

        if body_start is not None and body_start < body_end:
            body_part = rest[body_start:body_end]
            for fm in FIELD_DECL_RE.finditer(body_part):
                fname = fm.group("name")
                fty = fm.group("ty").strip()
                local_fields[(file_key, current_struct)][fname] = fty
                global_fields[current_struct][fname] = fty

        if closed:
            current_struct = None


def _bare_type_name(type_expr: str) -> str:
    t = type_expr.strip()
    if "<" in t:
        t = t.split("<", 1)[0].strip()
    if "." in t:
        t = t.rsplit(".", 1)[-1].strip()
    return t


def _unwrap_index_type(type_expr: str) -> str | None:
    """Given `Vec<T>`, `[T]`, or `[T; N]`, return element type `T`."""
    t = type_expr.strip()
    m = re.match(r"^(?:std\.)?Vec\s*<\s*(.+)\s*>$", t)
    if m:
        return m.group(1).strip()
    if t.startswith("[") and t.endswith("]"):
        inner = t[1:-1].strip()
        if ";" in inner:
            return inner.split(";", 1)[0].strip()
        return inner
    return None


def _extract_receiver_before_dot(text: str, dot_pos: int) -> str:
    """
    Walk backward from `dot_pos` (the `.` in `.push(`) to extract a receiver
    chain like `p.tank0.first` or `f.delays[j]` without swallowing preceding
    keywords like `return` or `if`. Returns `""` for call/expression receivers
    such as `foo().push(x)`.
    """
    i = dot_pos - 1
    while i >= 0 and text[i].isspace():
        i -= 1
    end = i + 1
    if i < 0:
        return ""
    bracket_depth = 0
    while i >= 0:
        ch = text[i]
        if ch == "]":
            bracket_depth += 1
            i -= 1
            continue
        if ch == "[":
            if bracket_depth == 0:
                break
            bracket_depth -= 1
            i -= 1
            continue
        if bracket_depth > 0:
            i -= 1
            continue
        if ch.isalnum() or ch == "_" or ch == ".":
            i -= 1
            continue
        break
    return text[i + 1 : end].strip()


def _resolve_receiver_type(
    recv_expr: str,
    var_types: dict[str, str],
    enclosing_recv_type: str | None,
    file_key: str,
    local_fields: dict[tuple[str, str], dict[str, str]],
    global_fields: dict[str, dict[str, str]],
) -> str | None:
    """Best-effort static type resolution for `a.b[i].c` receiver expressions."""
    expr = re.sub(r"\s+", "", recv_expr.strip())
    if not expr:
        return None
    tokens = re.findall(r"[A-Za-z_][A-Za-z0-9_]*|\[[^\]]*\]", expr)
    if not tokens:
        return None

    root = tokens[0]
    cur_ty = var_types.get(root)
    if cur_ty is None and root == "self" and enclosing_recv_type:
        cur_ty = enclosing_recv_type
    if cur_ty is None:
        return None

    for tok in tokens[1:]:
        if tok.startswith("["):
            cur_ty = _unwrap_index_type(cur_ty)
            if cur_ty is None:
                return None
        else:
            bare = _bare_type_name(cur_ty)
            fields = local_fields.get((file_key, bare)) or global_fields.get(bare)
            if not fields or tok not in fields:
                return None
            cur_ty = fields[tok]

    return cur_ty


def _find_body_open_col(
    code: str,
    start_col: int,
    paren_depth: int,
    skip_clause_braces: bool,
    clause_brace_depth: int,
) -> tuple[int | None, int, bool, int]:
    """
    Scan a function signature line from `start_col` to find the opening `{` of
    the function body (ignoring `{ ... }` belonging to `needs { ... }`,
    `fails { ... }`, or `ensures { ... }` clauses).
    """
    i = start_col
    n = len(code)
    while i < n:
        ch = code[i]
        if ch == "(":
            paren_depth += 1
        elif ch == ")":
            if paren_depth > 0:
                paren_depth -= 1
        elif paren_depth == 0:
            if skip_clause_braces:
                if ch == "{":
                    clause_brace_depth += 1
                elif ch == "}":
                    clause_brace_depth -= 1
                    if clause_brace_depth <= 0:
                        skip_clause_braces = False
                        clause_brace_depth = 0
                i += 1
                continue
            if ch == "{":
                prefix = code[:i].rstrip()
                if re.search(r"\b(?:needs|fails|ensures)$", prefix):
                    skip_clause_braces = True
                    clause_brace_depth = 1
                    i += 1
                    continue
                return i, paren_depth, skip_clause_braces, clause_brace_depth
        i += 1
    return None, paren_depth, skip_clause_braces, clause_brace_depth


def check_pure_source(
    text: str,
    label: str,
    local_fields: dict[tuple[str, str], dict[str, str]],
    global_fields: dict[str, dict[str, str]],
    check_workspace_rules: bool = False,
) -> list[str]:
    """Audit a single `.blood` source string under pure DSP + RT allocation rules."""
    errors: list[str] = []
    state = LexState()

    # RT function tracking state
    pending_budget_zero = False
    pending_allow_alloc = False
    in_rt_sig = False
    in_rt_body = False
    rt_fn_label = ""
    rt_allow_alloc = False
    enclosing_recv_type: str | None = None
    var_types: dict[str, str] = {}
    sig_paren_depth = 0
    sig_skip_clause = False
    sig_clause_depth = 0
    body_brace_depth = 0

    for lineno, raw in enumerate(text.splitlines(), 1):
        scanned = scan_line(raw, state)
        code = scanned.code
        stripped = code.strip()

        # 1. File-wide forbidden patterns in pure DSP packages
        for pat, msg in FORBIDDEN_IN_PURE_DSP:
            if pat.search(code):
                errors.append(f"{label}:{lineno}: {msg}")

        if check_workspace_rules:
            for pat, msg in FORBIDDEN_EVERYWHERE:
                if pat.search(code):
                    errors.append(f"{label}:{lineno}: {msg}")

        # 2. RT / per-sample allocation checks
        body_check_start: int | None = None
        body_check_end: int = len(code)

        if not in_rt_sig and not in_rt_body:
            if BUDGET_ZERO_RE.search(code):
                pending_budget_zero = True
            if scanned.allow_alloc and not stripped:
                pending_allow_alloc = True

            m_fn = RT_FN_DECL_RE.search(code)
            if m_fn:
                fn_name = m_fn.group("name")
                recv = m_fn.group("recv")
                is_rt = pending_budget_zero or (fn_name in RT_FUNC_NAMES)
                fn_allow = pending_allow_alloc or scanned.allow_alloc
                pending_budget_zero = False
                pending_allow_alloc = False

                if is_rt:
                    in_rt_sig = True
                    rt_fn_label = f"{recv}.{fn_name}" if recv else fn_name
                    rt_allow_alloc = fn_allow
                    enclosing_recv_type = recv
                    var_types = {}
                    sig_paren_depth = 0
                    sig_skip_clause = False
                    sig_clause_depth = 0
                    # Extract any typed params appearing on the signature line
                    for pm in PARAM_DECL_RE.finditer(code[m_fn.end() - 1 :]):
                        var_types[pm.group("name")] = pm.group("ty").strip()

                    open_col, sig_paren_depth, sig_skip_clause, sig_clause_depth = (
                        _find_body_open_col(
                            code, m_fn.end() - 1, sig_paren_depth, sig_skip_clause, sig_clause_depth
                        )
                    )
                    if open_col is not None:
                        in_rt_sig = False
                        in_rt_body = True
                        body_brace_depth = 1
                        body_check_start = open_col + 1
            elif stripped and not stripped.startswith("@"):
                pending_budget_zero = False
                pending_allow_alloc = False
        elif in_rt_sig:
            if scanned.allow_alloc:
                rt_allow_alloc = True
            for pm in PARAM_DECL_RE.finditer(code):
                var_types[pm.group("name")] = pm.group("ty").strip()
            open_col, sig_paren_depth, sig_skip_clause, sig_clause_depth = (
                _find_body_open_col(code, 0, sig_paren_depth, sig_skip_clause, sig_clause_depth)
            )
            if open_col is not None:
                in_rt_sig = False
                in_rt_body = True
                body_brace_depth = 1
                body_check_start = open_col + 1
        elif in_rt_body:
            body_check_start = 0

        if in_rt_body and body_check_start is not None:
            # Advance brace depth across the active portion of this line to locate body end
            close_col: int | None = None
            for idx in range(body_check_start, len(code)):
                ch = code[idx]
                if ch == "{":
                    body_brace_depth += 1
                elif ch == "}":
                    body_brace_depth -= 1
                    if body_brace_depth <= 0:
                        close_col = idx
                        break

            if close_col is not None:
                body_check_end = close_col

            body_slice = code[body_check_start:body_check_end]

            # Track local variable types within the RT body
            for lm in LET_TYPED_RE.finditer(body_slice):
                var_types[lm.group("name")] = lm.group("ty").strip()
            for lm in LET_CTOR_RE.finditer(body_slice):
                var_types.setdefault(lm.group("name"), lm.group("ty").strip())

            if not rt_allow_alloc and not scanned.allow_alloc:
                # 2a. Explicit allocating constructors
                for pat, msg in RT_ALLOC_PATTERNS:
                    if pat.search(body_slice):
                        errors.append(f"{label}:{lineno}: [{rt_fn_label}] {msg}")

                # 2b. `.push(` calls (allow known fixed-capacity non-allocating ring buffers)
                for pm in PUSH_CALL_RE.finditer(body_slice):
                    recv_expr = _extract_receiver_before_dot(body_slice, pm.start())
                    recv_ty = (
                        _resolve_receiver_type(
                            recv_expr,
                            var_types,
                            enclosing_recv_type,
                            label,
                            local_fields,
                            global_fields,
                        )
                        if recv_expr
                        else None
                    )
                    if recv_ty is not None and _bare_type_name(recv_ty) in NON_ALLOC_PUSH_TYPES:
                        continue
                    recv_disp = recv_expr if recv_expr else "<expr>"
                    errors.append(
                        f"{label}:{lineno}: [{rt_fn_label}] Heap-allocating `.push(` "
                        f"on `{recv_disp}` is forbidden inside RT audio functions "
                        f"(use pre-allocated storage or `// lint-rt: allow-alloc`)"
                    )

                # 2c. String interpolation (`${...}` / `$ident`) inside RT body strings
                for str_col, str_body in scanned.interp_strings:
                    if body_check_start <= str_col < body_check_end:
                        if STRING_INTERP_RE.search(str_body):
                            errors.append(
                                f"{label}:{lineno}: [{rt_fn_label}] String interpolation "
                                f"(`${{...}}`/`$var`) allocates on the heap and is forbidden "
                                f"inside RT audio functions"
                            )

            if close_col is not None:
                in_rt_body = False
                rt_fn_label = ""
                rt_allow_alloc = False
                enclosing_recv_type = None
                var_types = {}

    return errors


def check_workspace_source(text: str, label: str) -> list[str]:
    """Audit any workspace `.blood` source for Blood 0.0.26 RT traps."""
    errors: list[str] = []
    state = LexState()
    for lineno, raw in enumerate(text.splitlines(), 1):
        code = scan_line(raw, state).code
        for pat, msg in FORBIDDEN_EVERYWHERE:
            if pat.search(code):
                errors.append(f"{label}:{lineno}: {msg}")
    return errors


def run_self_test() -> int:
    """Run deterministic self-tests covering Issue #10 fixes and RT allocation rules."""
    cases: list[tuple[str, str, bool]] = [
        # Required Issue #10 cases
        ("bare_struct_channel_pass", "pub struct Channel { pub gain: f32 }", True),
        ("qualified_sync_channel_fail", "let c = std.sync.Channel.new()", False),
        ("qualified_sync_mutex_fail", "let m = std.sync.Mutex.new(0)", False),
        (
            "vec_with_capacity_in_tick_fail",
            "pub fn Foo.tick(mut self) { let v = Vec.with_capacity<f32>(4u64) }",
            False,
        ),
        (
            "clean_step_pass",
            "pub fn Foo.step(mut self, x: f32) -> f32 { x * 0.5f32 }",
            True,
        ),
        # Bare identifier / comment / string edge cases
        (
            "bare_channel_strip_and_mutex_ident_pass",
            "pub struct ChannelStrip { pub gain: f32 }\npub fn channel(x: f32) -> f32 { x }\npub struct MutexFree { pub v: u32 }",
            True,
        ),
        (
            "multiline_block_comment_pass",
            "/* std.sync.Mutex.new(0)\n   std.sync.Channel.new()\n   std.sync.Barrier.new(2) */\npub fn ok() -> i32 { 0 }",
            True,
        ),
        (
            "qualified_sync_in_string_pass",
            'pub fn info() -> str { "avoid std.sync.Mutex and std.sync.Channel" }',
            True,
        ),
        ("qualified_sync_barrier_fail", "let b = std.sync.Barrier.new(2u64)", False),
        ("use_sync_mutex_fail", "use std.sync.Mutex", False),
        # RT allocation checks: Vec, push, Box, std.hot, string interpolation, @budget
        (
            "vec_new_in_process_fail",
            "pub fn Dsp.process(mut self) { let v = Vec.new<f32>() }",
            False,
        ),
        (
            "vec_filled_in_render_stereo_fail",
            "pub fn Synth.render_stereo(mut self) { let v = Vec.filled<f32>(64u64, 0.0f32) }",
            False,
        ),
        (
            "vec_push_in_step_fail",
            "pub fn Foo.step(mut v: Vec<f32>, x: f32) { v.push(x) }",
            False,
        ),
        (
            "delayline_push_in_tick_pass",
            "pub struct Fx { pub dly: blood_dsp_core.delay.DelayLine }\npub fn Fx.tick(mut fx: Fx, x: f32) { fx.dly.push(x) }",
            True,
        ),
        (
            "vec_of_delayline_push_without_index_fail",
            "pub struct Fx { pub delays: Vec<blood_dsp_core.delay.DelayLine> }\npub fn Fx.tick(mut fx: Fx, d: blood_dsp_core.delay.DelayLine) { fx.delays.push(d) }",
            False,
        ),
        (
            "vec_of_delayline_indexed_push_pass",
            "pub struct Fx { pub delays: Vec<blood_dsp_core.delay.DelayLine> }\npub fn Fx.tick(mut fx: Fx, x: f32) { fx.delays[0].push(x) }",
            True,
        ),
        (
            "call_expr_push_in_tick_fail",
            "pub fn Fx.tick(mut self, x: f32) { get_vec().push(x) }",
            False,
        ),
        (
            "return_delayline_push_in_tick_pass",
            "pub struct Fx { pub dly: blood_dsp_core.delay.DelayLine }\npub fn Fx.tick(mut fx: Fx, x: f32) { return fx.dly.push(x) }",
            True,
        ),
        (
            "string_interp_braced_in_process_fail",
            'pub fn Foo.process(mut self, x: f32) -> f32 { let s = "x=${x}"; x }',
            False,
        ),
        (
            "string_interp_bare_in_tick_fail",
            'pub fn Foo.tick(mut self, x: f32) -> f32 { let s = "x=$x"; x }',
            False,
        ),
        (
            "escaped_dollar_in_step_pass",
            'pub fn Foo.step(mut self, x: f32) -> f32 { let s = "cost $$10"; x }',
            True,
        ),
        (
            "raw_string_braces_in_step_pass",
            'pub fn Foo.step(mut self, x: f32) -> f32 { let s = r"${not_interp}"; x }',
            True,
        ),
        (
            "budget_zero_helper_box_new_fail",
            "@budget(max_heap_allocs: 0, max_buffer_copies: 0)\npub fn helper() { let b = Box.new(1i32) }",
            False,
        ),
        (
            "try_box_new_in_process_sample_fail",
            "pub fn Audio.process_sample(mut self) { let h = std.hot.try_box_new(1i32) }",
            False,
        ),
        (
            "allow_alloc_line_opt_out_pass",
            "pub fn Foo.tick(mut self) {\n    let v = Vec.new<f32>() // lint-rt: allow-alloc\n}",
            True,
        ),
        (
            "allow_alloc_fn_opt_out_pass",
            "// lint-rt: allow-alloc\npub fn NonRt.step(mut self) { let v = Vec.new<f32>() }",
            True,
        ),
        (
            "non_rt_setup_alloc_pass",
            "pub fn Foo.prepare(mut self) { let v = Vec.with_capacity<f32>(128u64); v.push(0.0f32) }",
            True,
        ),
        (
            "claimed_nested_tuple_fail",
            "match x { .Claimed((a, b)) => a }",
            False,
        ),
    ]

    failed = 0
    for name, src, expect_pass in cases:
        local_fields: dict[tuple[str, str], dict[str, str]] = {}
        global_fields: dict[str, dict[str, str]] = {}
        collect_struct_fields(src, f"<self-test:{name}>", local_fields, global_fields)
        errs = check_pure_source(
            src,
            f"<self-test:{name}>",
            local_fields,
            global_fields,
            check_workspace_rules=True,
        )
        passed = (len(errs) == 0) == expect_pass
        if not passed:
            failed += 1
            want = "PASS" if expect_pass else "FAIL"
            got = "PASS" if not errs else f"FAIL ({errs})"
            print(f"  FAIL [{name}]: expected {want}, got {got}", file=sys.stderr)

    if failed:
        print(f"lint-rt --self-test FAILED: {failed}/{len(cases)} cases failed", file=sys.stderr)
        return 1

    print(f"lint-rt --self-test OK: {len(cases)}/{len(cases)} cases passed")
    return 0


def _collect_target_packages(target_paths: list[str]) -> list[Path]:
    """Resolve user-supplied package directories (or workspace dirs containing package.blood)."""
    resolved: list[Path] = []
    seen: set[Path] = set()
    for raw in target_paths:
        p = Path(raw).resolve()
        if not p.exists():
            raise FileNotFoundError(f"Path not found: {raw}")
        if p.is_file():
            p = p.parent
        if (p / "package.blood").is_file():
            if p not in seen:
                seen.add(p)
                resolved.append(p)
        else:
            found = sorted(m.parent for m in p.rglob("package.blood"))
            if found:
                for d in found:
                    if d not in seen:
                        seen.add(d)
                        resolved.append(d)
            elif p not in seen:
                seen.add(p)
                resolved.append(p)
    return resolved


def main(argv: list[str] | None = None) -> int:
    args = sys.argv[1:] if argv is None else argv
    if "--self-test" in args:
        return run_self_test()

    target_args = [a for a in args if not a.startswith("-")]
    errors: list[str] = []

    # Pre-scan struct definitions across pure packages so cross-file DelayLine fields resolve.
    local_fields: dict[tuple[str, str], dict[str, str]] = {}
    global_fields: dict[str, dict[str, str]] = {}
    pure_files: list[tuple[Path, str, str]] = []

    if target_args:
        try:
            target_pkgs = _collect_target_packages(target_args)
        except FileNotFoundError as exc:
            print(f"lint-rt FAILED: {exc}", file=sys.stderr)
            return 2

        cwd = Path.cwd().resolve()

        def _display(p: Path) -> str:
            try:
                return str(p.relative_to(cwd))
            except ValueError:
                return str(p)

        for pkg_dir in target_pkgs:
            manifest = pkg_dir / "package.blood"
            if manifest.exists():
                text = manifest.read_text()
                if not re.search(r"\bcaps\s*:\s*\[\s*\]", text):
                    errors.append(f"{_display(manifest)}: pure DSP package MUST explicitly declare `caps: []`")
                if re.search(r"\bffi\s*:", text):
                    errors.append(f"{_display(manifest)}: pure DSP package MUST NOT declare `ffi:`")
            for bf in sorted(pkg_dir.rglob("*.blood")):
                if bf.name == "package.blood" or bf.name.endswith("_tests.blood"):
                    continue
                rel = _display(bf)
                src = bf.read_text()
                collect_struct_fields(src, rel, local_fields, global_fields)
                pure_files.append((bf, rel, src))

        for bf, rel, src in pure_files:
            errors.extend(check_pure_source(src, rel, local_fields, global_fields, check_workspace_rules=True))

        if errors:
            print("lint-rt FAILED:", file=sys.stderr)
            for e in errors:
                print(f"  - {e}", file=sys.stderr)
            return 1

        print(f"lint-rt OK: audited {len(target_pkgs)} package(s), {len(pure_files)} Blood source file(s) (0 violations)")
        return 0

    for pkg_dir in PURE_PACKAGES:
        manifest = pkg_dir / "package.blood"
        if not manifest.exists():
            errors.append(f"{manifest.relative_to(ROOT)}: missing package.blood")
            continue
        text = manifest.read_text()
        if not re.search(r"\bcaps\s*:\s*\[\s*\]", text):
            errors.append(f"{manifest.relative_to(ROOT)}: pure DSP package MUST explicitly declare `caps: []`")
        if re.search(r"\bffi\s*:", text):
            errors.append(f"{manifest.relative_to(ROOT)}: pure DSP package MUST NOT declare `ffi:`")

        for bf in sorted(pkg_dir.rglob("*.blood")):
            if bf.name == "package.blood" or bf.name.endswith("_tests.blood"):
                continue
            rel = str(bf.relative_to(ROOT))
            src = bf.read_text()
            collect_struct_fields(src, rel, local_fields, global_fields)
            pure_files.append((bf, rel, src))

    # 1. Pure package rules + RT allocation checks
    for bf, rel, src in pure_files:
        errors.extend(check_pure_source(src, rel, local_fields, global_fields))

    # 2. Workspace-wide Blood 0.0.26 RT traps
    for base in ALL_SOURCE_DIRS:
        if not base.exists():
            continue
        for bf in sorted(base.rglob("*.blood")):
            if bf.name == "package.blood":
                continue
            rel = str(bf.relative_to(ROOT))
            errors.extend(check_workspace_source(bf.read_text(), rel))

    if errors:
        print("lint-rt FAILED:", file=sys.stderr)
        for e in errors:
            print(f"  - {e}", file=sys.stderr)
        return 1

    print(f"lint-rt OK: audited {len(PURE_PACKAGES)} pure DSP packages + workspace Blood sources (0 violations)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
