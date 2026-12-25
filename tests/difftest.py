#!/usr/bin/env python3
"""Randomized differential tests for mini-regex against Python's re module.

Two kinds of cases are checked:

* Engine API: random patterns from the supported subset (plus curated tricky
  cases) are compiled and run through tests/rx_probe (which uses the public C
  API). search, search with an offset, fullmatch and find-all results
  (whole-match span and every capture group span) are compared with the
  equivalent Python re calls on bytes.

* CLI: random options, patterns, files and stdin are fed to the mini-regex
  binary and compared (stdout bytes and exit status) with a Python reference
  grep implementation.

Generated patterns never quantify a nullable subexpression except with a
single optional copy (?, {0}, {1}), never nest quantifiers, and use short
random texts. Those areas are covered by curated cases and unit tests; they
are also where Python's backtracking engine has nullable-repeat corner cases
that differ from the Pike VM (documented in README.md).
"""
import argparse
import json
import os
import random
import re
import subprocess
import sys
import tempfile
import time

DEFAULT_SEED = 20261225
DEFAULT_CASES = 2500
DEFAULT_CLI_CASES = 150

PAT_LETTERS = [b"abc", b"ab01_ \t", b"aAbBcC", b"abcxyz", b"abAB01_ "]
TEXT_ALPHABETS = [b"abc", b"ab01_ \t\n", b"aAbBcC", b"abcxyz \n"]
CLASS_ESCAPES = [b"\\d", b"\\D", b"\\w", b"\\W", b"\\s", b"\\S"]
RANGES = [
    (b"a", b"c"), (b"a", b"z"), (b"0", b"9"), (b"A", b"C"),
    (b"0", b"5"), (b"b", b"d"), (b"x", b"z"), (b"A", b"Z"),
]


# ---------------------------------------------------------------------------
# Pattern generator (only constructs supported by both engines)
# ---------------------------------------------------------------------------

def nullable(node):
    kind = node[0]
    if kind in ("lit", "cls", "dot"):
        return False
    if kind in ("anchor", "empty"):
        return True
    if kind == "group":
        return nullable(node[1])
    if kind == "cat":
        return all(nullable(c) for c in node[1])
    if kind == "alt":
        return any(nullable(c) for c in node[1])
    if kind == "rep":
        if node[2] == 0:
            return True
        return nullable(node[1])
    raise AssertionError(kind)


def has_quant(node):
    kind = node[0]
    if kind == "rep":
        return True
    if kind == "group":
        return has_quant(node[1])
    if kind in ("cat", "alt"):
        return any(has_quant(c) for c in node[1])
    return False


def gen_class(rng, pat_letters):
    neg = rng.random() < 0.25
    items = []
    for _ in range(rng.randint(1, 3)):
        r = rng.random()
        if r < 0.30:
            items.append(rng.choice(CLASS_ESCAPES))
        elif r < 0.55:
            lo, hi = rng.choice(RANGES)
            if rng.random() < 0.5 and (lo, hi) != (b"a", b"z"):
                # Random small valid range inside letters or digits.
                base_lo = rng.choice([b"a", b"A", b"0", b"b", b"x"])
                if base_lo.isdigit():
                    base_hi = bytes([rng.randint(base_lo[0], ord("9"))])
                elif base_lo.isupper():
                    base_hi = bytes([rng.randint(base_lo[0], ord("Z"))])
                else:
                    base_hi = bytes([rng.randint(base_lo[0], ord("z"))])
                lo, hi = base_lo, base_hi
            items.append(lo + b"-" + hi)
        else:
            ch = rng.choice(pat_letters)
            if ch in b"\\^-[]":
                continue
            items.append(bytes([ch]))
    if not items:
        items.append(bytes([rng.choice(b"ab01")]))
    return b"[" + (b"^" if neg else b"") + b"".join(items) + b"]"


def gen_atom(rng, depth, pat_letters):
    r = rng.random()
    if r < 0.34:
        return ("lit", rng.choice(pat_letters))
    if r < 0.52:
        return ("cls", gen_class(rng, pat_letters))
    if r < 0.60:
        return ("dot",)
    if r < 0.67:
        return ("anchor", rng.choice([b"^", b"$"]))
    if depth < 2 and r < 0.82:
        child = gen_alt(rng, depth + 1, pat_letters)
        cap = rng.random() < 0.65
        return ("group", child, cap)
    return ("lit", rng.choice(pat_letters))


def gen_piece(rng, depth, pat_letters):
    atom = gen_atom(rng, depth, pat_letters)
    if atom[0] == "anchor":
        return atom
    # Avoid nested quantifiers: keeping the generated patterns free of
    # constructs that make Python's backtracking engine exponential keeps
    # the differential suite fast and deterministic.
    if atom[0] == "group" and has_quant(atom):
        return atom
    r = rng.random()
    if r < 0.44:
        return atom
    if r < 0.54:
        q = (0, -1)  # *
    elif r < 0.62:
        q = (1, -1)  # +
    elif r < 0.72:
        q = (0, 1)   # ?
    elif r < 0.79:
        n = rng.randint(0, 2)
        q = (n, n)
    elif r < 0.86:
        n = rng.randint(0, 2)
        q = (n, -1)
    else:
        n = rng.randint(0, 2)
        m = rng.randint(n, 3)
        q = (n, m)

    # Keep the generated subset inside the region where Python's
    # backtracking engine and any Pike VM agree exactly. Repeating a
    # nullable body is the tricky corner: Python stops a repeat after an
    # iteration matches the empty string, and allows only one optional copy.
    # The generator therefore applies only ?, {0}, {1} to nullable atoms.
    if nullable(atom) and q not in ((0, 1), (0, 0), (1, 1)):
        q = rng.choice([(0, 1), (0, 1), (0, 0), (1, 1)])
    lazy = rng.random() < 0.18
    return ("rep", atom, q[0], q[1], lazy)


def gen_cat(rng, depth, pat_letters):
    if rng.random() < 0.10:
        return ("empty",)
    choices = [1, 1, 1, 2, 2, 3, 3, 4] if depth == 0 else [1, 1, 1, 2, 2]
    n = rng.choice(choices)
    kids = [gen_piece(rng, depth, pat_letters) for _ in range(n)]
    if len(kids) == 1:
        return kids[0]
    return ("cat", kids)


def gen_alt(rng, depth, pat_letters):
    if depth >= 2 or rng.random() < 0.72:
        return gen_cat(rng, depth, pat_letters)
    nb = rng.randint(2, 3)
    # An alternative that is a group keeps nesting bounded by depth too.
    branches = [gen_cat(rng, depth, pat_letters) for _ in range(nb)]
    return ("alt", branches)


def render_atom(node):
    kind = node[0]
    if kind == "lit":
        return bytes([node[1]])
    if kind == "cls":
        return node[1]
    if kind == "dot":
        return b"."
    if kind == "anchor":
        return node[1]
    if kind == "empty":
        return b""
    if kind == "group":
        child, cap = node[1], node[2]
        return (b"(" if cap else b"(?:") + render(child) + b")"
    if kind == "cat":
        return b"".join(render(c) for c in node[1])
    if kind == "alt":
        return b"|".join(render(c) for c in node[1])
    raise AssertionError(kind)


def render(node):
    if node[0] != "rep":
        return render_atom(node)
    _, child, mn, mx, lazy = node
    if (mn, mx) == (0, -1):
        q = b"*"
    elif (mn, mx) == (1, -1):
        q = b"+"
    elif (mn, mx) == (0, 1):
        q = b"?"
    elif mn == mx:
        q = b"{%d}" % mn
    elif mx == -1:
        q = b"{%d,}" % mn
    else:
        q = b"{%d,%d}" % (mn, mx)
    return render_atom(child) + q + (b"?" if lazy else b"")


def gen_pattern(rng, depth=0, pat_letters=None):
    if pat_letters is None:
        pat_letters = rng.choice(PAT_LETTERS)
    # Stay well below the engine's limits (16 groups, 8192 states) so the
    # generated subset is accepted by both implementations.
    for _ in range(1000):
        pat = render(gen_alt(rng, depth, pat_letters))
        captures = sum(
            1 for i, c in enumerate(pat)
            if c == 0x28 and (i + 1 >= len(pat) or pat[i + 1] != 0x3F)
        )
        if captures <= 8 and len(pat) <= 240:
            return pat
    return b"a"


# ---------------------------------------------------------------------------
# Engine differential cases
# ---------------------------------------------------------------------------

def gen_engine_case(rng):
    theme = rng.randrange(5)
    if theme < 4:
        letters = PAT_LETTERS[theme]
        alpha = TEXT_ALPHABETS[theme]
        n = rng.choice([0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 6, 7, 8, 9, 10, 11, 12])
        text = bytes(rng.choice(alpha) for _ in range(n))
    else:
        letters = b"abAB01_ "
        n = rng.randint(0, 12)
        text = bytes(rng.randrange(256) for _ in range(n))
    pat = gen_pattern(rng, 0, letters)
    fl = rng.randrange(8)
    pflags = ((re.I if fl & 1 else 0) |
              (re.M if fl & 2 else 0) |
              (re.S if fl & 4 else 0))
    return pat, text, pflags, fl


def curated_engine_cases():
    C = []
    # (pattern, text, python flags)
    C += [
        (b"abc", b"xxabcyy", 0),
        (b"abc", b"ab", 0),
        (b"", b"abc", 0),
        (b"", b"", 0),
        (b"a|", b"abc", 0),
        (b"|a", b"abc", 0),
        (b"|a", b"abc", re.I),
        (b"(?:|ab)", b"ab", 0),
        (b"a*?", b"aaa", 0),
        (b"a??", b"aa", 0),
        (b"(?:b*?|a)", b"ab", 0),
        (b"a|ab", b"ab", 0),
        (b"ab|a", b"ab", 0),
        (b"(a|ab)c", b"abc", 0),
        (b"a|bc|def", b"zzdefbc", 0),
        (b"a(b|c)d", b"acd", 0),
        (b"ab|cd", b"xcdab", 0),
        (b"(a|b)+", b"abba", 0),
        (b"(a|b)+?", b"abba", 0),
        (b"(ab)*", b"ababab", 0),
        (b"(ab)*?", b"abababx", 0),
        (b"(a)(b)", b"ab", 0),
        (b"(a(b))c", b"xxabc", 0),
        (b"(a)?b", b"b", 0),
        (b"(a)?b", b"ab", 0),
        (b"(a)|(b)", b"b", 0),
        (b"((a)|b)*", b"ab", 0),
        (b"((a)|(b))*", b"ab", 0),
        (b"((a)?b)*", b"abb", 0),
        (b"(a{2,3})", b"aaaa", 0),
        (b"a{2,3}", b"a", 0),
        (b"a{0}", b"aaa", 0),
        (b"(a){0}", b"a", 0),
        (b"a{2,}?", b"aaaa", 0),
        (b"a+?a", b"aaaa", 0),
        (b"a*?a", b"aaaa", 0),
        (b"a{1,3}?", b"aaaa", 0),
        (b".", b"\n", 0),
        (b".", b"\n", re.S),
        (b"a.c", b"a\nc", re.S),
        (b"a.c", b"a\nc", 0),
        (b".+", b"a\nb", re.S),
        (b"^abc$", b"abc", 0),
        (b"^abc$", b"xabc", 0),
        (b"abc$", b"abc\n", 0),
        (b"abc$", b"abc\nx", 0),
        (b"^", b"a\nb", re.M),
        (b"$", b"a\nb", re.M),
        (b"^$", b"\n", re.M),
        (b"^b", b"a\nb", 0),
        (b"^b", b"a\nb", re.M),
        (b"a$", b"a\nb", re.M),
        (b"^a.*b$", b"a\nb", re.S),
        (b"(^a|b$)", b"x\na\nb\nx", re.M),
        (b"^a|b$", b"x\na\nb\nx", re.M),
        (b"[abc]+", b"xxabcabz", 0),
        (b"[^a]+", b"aaabbbaaa", 0),
        (b"[a-z]+", b"123abcXYZ", 0),
        (b"[A-Za-z0-9_]+", b"  foo_123  ", 0),
        (b"[]a]", b"x]y", 0),
        (b"[^]]+", b"ab]cd", 0),
        (b"[]-a]", b"^_`abz", 0),
        (b"[a-]+", b"a-b", 0),
        (b"[-a]+", b"-a-b", 0),
        (b"[a\\-z]+", b"a-z", 0),
        (b"[\\]]", b"]", 0),
        (b"[\\\\]", b"\\", 0),
        (b"[a-b-c]+", b"a-bc-d", 0),
        (b"[--0]+", b",-./012", 0),
        (b"[\\d\\s]+", b"12 34\tx", 0),
        (b"[^\\d]+", b"123abc456", 0),
        (b"\\d+", b"ab123cd45", 0),
        (b"\\D+", b"123abc456", 0),
        (b"\\w+", b"hi there_42!", 0),
        (b"\\W+", b"hi there_42!", 0),
        (b"\\s+", b"a \t\n\r\f\v b", 0),
        (b"\\S+", b"  abc  def  ", 0),
        (b"\\d\\D\\w\\W\\s\\S", b"1x_! y", 0),
        (b"[0-9a-fA-F]+", b"zzDeadBeef99zz", 0),
        (b"[^a-c]+", b"abcxyzabc", 0),
        (b"(?:abc)+", b"abcabcx", 0),
        (b"(?:ab|cd)+?", b"abcdab", 0),
        (b"(?:)", b"abc", 0),
        (b"(?:)*", b"abc", 0),
        (b"abc", b"ABC", re.I),
        (b"aBc", b"AbC", re.I),
        (b"[a-c]+", b"xABCy", re.I),
        (b"[^a]+", b"aAbB", re.I),
        (b"[A-Z]+", b"abcDEFghi", re.I),
        (b"\\w+", b"AbC_12", re.I),
        (b"(abc)+", b"ABCabcAbC", re.I),
        (b"\\n", b"a\nb", 0),
        (b"\\r\\t", b"x\r\ty", 0),
        (b"\\.\\*\\+\\?\\^\\(\\)\\[\\]\\{\\}\\|\\\\", b"x.*+?^()[]{}|\\y", 0),
        (b"a\\/b\\_c", b"a/b_c", 0),
    ]
    # Byte values: NUL and high bytes in text, escapes and classes.
    C += [
        (b"a\x00b", b"a\x00b", 0),
        (b"a.b", b"a\x00b", 0),
        (b"a.c", b"a\xffc", 0),
        (b"[^a]", b"\x00\xffa", 0),
        (b"\\d+", b"\xb2" + b"123", 0),
        (b"\\w+", b"\xe9abc", 0),
        (b"\\s+", b"\xa0 \t", 0),
        (b".", b"\xff", 0),
        (b"\\\xff", b"\xff", 0),
        (b"[\xff]", b"\xff", 0),
        (b"(\xc3\xa9)+", b"\xc3\xa9\xc3\xa9", 0),
        (b"\xc3\xa9", b"\xc3\x89", re.I),
        (b"[\xc3\xa9]", b"\xc3\x89", re.I),
        (b"[\xc0-\xff]+", b"\x7f\x80\xc3\xff", 0),
        (b"(\xff|a)+", b"a\xff\xff", 0),
    ]
    out = []
    for pat, text, pf in C:
        cf = ((1 if pf & re.I else 0) |
              (2 if pf & re.M else 0) |
              (4 if pf & re.S else 0))
        out.append((pat, text, pf, cf))
    return out


def py_flat(m):
    if m is None:
        return None
    groups = []
    for i in range(1, m.re.groups + 1):
        s, e = m.span(i)
        groups.append(None if s == -1 else [s, e])
    return [m.start(), m.end(), groups]


def hx(b):
    return b.hex() if b else "-"


def build_engine_requests(cases, rng):
    reqs = []
    meta = []
    for pat, text, pflags, cflags in cases:
        rx = re.compile(pat, pflags)
        # 1. plain search from 0
        reqs.append("search %d %s %s 0" % (cflags, hx(pat), hx(text)))
        meta.append(("search", rx, pat, text, pflags, 0, py_flat(rx.search(text))))
        # 2. fullmatch
        reqs.append("fullmatch %d %s %s" % (cflags, hx(pat), hx(text)))
        meta.append(("fullmatch", rx, pat, text, pflags, 0,
                     py_flat(rx.fullmatch(text))))
        # 3. find-all (finditer progression)
        reqs.append("findall %d %s %s" % (cflags, hx(pat), hx(text)))
        meta.append(("findall", rx, pat, text, pflags, 0,
                     [py_flat(m) for m in rx.finditer(text)]))
        # 4. search from a nonzero offset on a subset of random cases
        if rng is not None and rng.random() < 0.25:
            start = rng.randrange(len(text) + 1)
            reqs.append("search %d %s %s %d" % (cflags, hx(pat), hx(text), start))
            meta.append(("search", rx, pat, text, pflags, start,
                         py_flat(rx.search(text, start))))
    return reqs, meta


def run_engine_checks(probe, cases, rng):
    reqs, meta = build_engine_requests(cases, rng)
    proc = subprocess.run(
        [probe],
        input=("\n".join(reqs) + "\n").encode("ascii"),
        stdout=subprocess.PIPE,
        stderr=subprocess.PIPE,
    )
    if proc.returncode != 0:
        print("probe failed with exit code %d" % proc.returncode)
        print(proc.stderr.decode("utf-8", "replace")[:4000])
        return None, 0, False
    lines = proc.stdout.splitlines()
    if len(lines) != len(reqs):
        print("probe returned %d responses for %d requests" % (len(lines), len(reqs)))
        return None, 0, False
    failures = 0
    for req, info, line in zip(reqs, meta, lines):
        kind, rx, pat, text, pflags, start, expected = info
        try:
            res = json.loads(line)
        except Exception as exc:  # noqa: BLE001
            print("bad JSON from probe: %r (%s)" % (line[:200], exc))
            failures += 1
            continue
        if not res.get("ok"):
            failures += 1
            if failures <= 20:
                print("COMPILE MISMATCH: pattern=%r text=%r flags=%r"
                      % (pat, text, pflags))
                print("  request: %s" % req)
                print("  probe:   %r" % (res,))
            continue
        got = res.get("match") if kind != "findall" else res.get("matches")
        if got != expected:
            failures += 1
            if failures <= 20:
                print("MISMATCH [%s] pattern=%r text=%r pyflags=%r start=%d"
                      % (kind, pat, text, pflags, start))
                print("  expected (python re): %r" % (expected,))
                print("  got (mini-regex):     %r" % (got,))
    return len(reqs), failures, failures == 0


# ---------------------------------------------------------------------------
# CLI differential tests
# ---------------------------------------------------------------------------

def ref_cli(pattern, operand_data, stdin_data, opts):
    """Python reference for the CLI's grep-like line behavior.

    operand_data: list of (name, data) for each file operand, in order, or
    empty for stdin only. A "-" operand is already mapped to its stdin data.
    """
    flags = ((re.I if "i" in opts else 0) |
             (re.M if "m" in opts else 0) |
             (re.S if "s" in opts else 0))
    rx = re.compile(pattern, flags)
    invert = "v" in opts
    quiet = "q" in opts
    count = "c" in opts
    only = "o" in opts
    linenum = "n" in opts
    print_name = len(operand_data) > 1

    if not operand_data:
        streams = [("(standard input)", stdin_data)]
    else:
        streams = list(operand_data)

    out = []
    selected_any = False
    for name, data in streams:
        lines = data.split(b"\n")
        if lines and lines[-1] == b"":
            lines.pop()
        sel_count = 0
        for lineno, line in enumerate(lines, 1):
            matched = rx.search(line) is not None
            selected = (not matched) if invert else matched
            if not selected:
                continue
            if quiet:
                return b"", 0
            selected_any = True
            sel_count += 1
            if count:
                continue
            prefix = b""
            if print_name:
                prefix += name.encode() + b":"
            if linenum:
                prefix += str(lineno).encode() + b":"
            if only:
                for m in rx.finditer(line):
                    if m.end() > m.start():
                        out.append(prefix + line[m.start():m.end()] + b"\n")
            else:
                out.append(prefix + line + b"\n")
        if count:
            prefix = (name.encode() + b":") if print_name else b""
            out.append(prefix + str(sel_count).encode() + b"\n")
    return b"".join(out), (0 if selected_any else 1)


def gen_cli_case(rng):
    pat_letters = b"abcAB01_ "
    pat = gen_pattern(rng, 0, pat_letters)
    # Random option subset; -o and -v are mutually exclusive.
    opts = set()
    if rng.random() < 0.35:
        opts.add("i")
    if rng.random() < 0.20:
        opts.add("v")
    if rng.random() < 0.30:
        opts.add("n")
    if rng.random() < 0.15:
        opts.add("c")
    if rng.random() < 0.25 and "v" not in opts:
        opts.add("o")
    if rng.random() < 0.15:
        opts.add("q")
    if rng.random() < 0.12:
        opts.add("m")
    if rng.random() < 0.12:
        opts.add("s")

    line_alphas = [b"abc", b"abAB01_ ", b"a\x00b\r", b"abcxyz", b"a1_ "]
    alpha = rng.choice(line_alphas)

    def file_bytes():
        nlines = rng.randint(0, 6)
        chunks = []
        for _ in range(nlines):
            ln = bytes(rng.choice(alpha) for _ in range(rng.randint(0, 14)))
            chunks.append(ln)
        data = b"\n".join(chunks)
        if nlines > 0 and rng.random() < 0.7:
            data += b"\n"
        if rng.random() < 0.15:
            data = data.replace(b"\n", b"\r\n")
        return data

    stdin_data = file_bytes()
    mode = rng.random()
    if mode < 0.2:
        operands = []
    else:
        nfiles = rng.randint(1, 3)
        operands = ["f%d" % i for i in range(nfiles)]
        if rng.random() < 0.15:
            operands.insert(rng.randrange(len(operands) + 1), "-")
    files = {}
    for name in operands:
        if name != "-":
            files[name] = file_bytes()
    use_dash_e = rng.random() < 0.2 and pat != b""
    return pat, opts, operands, files, stdin_data, use_dash_e


def as_cli_str(b):
    return b.decode("ascii", "surrogateescape")


def run_cli_case(rx_bin, tmpdir, pat, opts, operands, stdin_data,
                 use_dash_e):
    flags = ["-" + c for c in sorted(opts)]
    pstr = as_cli_str(pat)
    if use_dash_e:
        args = flags + ["-e", pstr] + operands
    else:
        args = flags + [pstr] + operands
    runs_stdin = (not operands) or ("-" in operands)
    input_data = stdin_data if runs_stdin else b""
    try:
        proc = subprocess.run(
            [rx_bin] + args,
            cwd=tmpdir,
            input=input_data,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=30,
        )
    except subprocess.TimeoutExpired:
        return None, b"TIMEOUT", b"", -1
    return proc.returncode, proc.stdout, proc.stderr, None


def cli_differential(rx_bin, n_cases, rng):
    failures = 0
    with tempfile.TemporaryDirectory(prefix="mr-cli-") as tmpdir:
        for idx in range(n_cases):
            pat, opts, operands, files, stdin_data, use_dash_e = \
                gen_cli_case(rng)
            # Stage the files for both the reference and the CLI.
            for name, data in files.items():
                with open(os.path.join(tmpdir, name), "wb") as fh:
                    fh.write(data)
            operand_data = [
                (name, stdin_data if name == "-" else files[name])
                for name in operands
            ]
            exp_out, exp_rc = ref_cli(pat, operand_data, stdin_data, opts)
            rc, out, err, exc = run_cli_case(
                rx_bin, tmpdir, pat, opts, operands, stdin_data,
                use_dash_e)
            if exc is not None or rc != exp_rc or out != exp_out:
                failures += 1
                if failures <= 10:
                    print("CLI MISMATCH case %d: pattern=%r opts=%r operands=%r"
                          % (idx, pat, sorted(opts), operands))
                    print("  files=%r stdin=%r dash_e=%r"
                          % (files, stdin_data, use_dash_e))
                    print("  expected rc=%d stdout=%r" % (exp_rc, exp_out))
                    print("  got      rc=%r stdout=%r stderr=%r"
                          % (rc, out, err[:400]))
    return n_cases, failures, failures == 0


# ---------------------------------------------------------------------------
# Main
# ---------------------------------------------------------------------------

def main():
    here = os.path.dirname(os.path.abspath(__file__))
    default_probe = os.environ.get("RX_PROBE",
                                   os.path.join(here, "..", "build", "rx_probe"))
    default_bin = os.environ.get("RX_BIN",
                                 os.path.join(here, "..", "mini-regex"))
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--probe", default=default_probe)
    ap.add_argument("--rx-bin", default=default_bin)
    ap.add_argument("--cases", type=int, default=DEFAULT_CASES,
                    help="number of random engine cases (each gives 3-4 requests)")
    ap.add_argument("--cli-cases", type=int, default=DEFAULT_CLI_CASES)
    ap.add_argument("--seed", type=int, default=DEFAULT_SEED)
    ap.add_argument("--skip-cli", action="store_true")
    args = ap.parse_args()

    probe = os.path.abspath(args.probe)
    rx_bin = os.path.abspath(args.rx_bin)
    start_time = time.perf_counter()
    rng = random.Random(args.seed)

    random_cases = [gen_engine_case(rng) for _ in range(args.cases)]
    curated = curated_engine_cases()

    # Random cases: requests with random start offsets use a separate RNG so
    # the case list itself stays reproducible regardless of request count.
    req_rng = random.Random(args.seed ^ 0x5A5A5A5A)
    n_rand, fail_rand, ok_rand = run_engine_checks(
        probe, random_cases, req_rng)
    if n_rand is None:
        return 1
    # Curated cases: include all search starts that are nonzero by adding a
    # dedicated set of offset checks.
    n_cur, fail_cur, ok_cur = run_engine_checks(
        probe, curated, random.Random(args.seed ^ 0x1234567))

    total_reqs = n_rand + n_cur
    total_fail = fail_rand + fail_cur
    elapsed = time.perf_counter() - start_time
    print("engine differential: %d random cases + %d curated cases = %d "
          "request comparisons, %d failed (seed %d, %.2fs)"
          % (len(random_cases), len(curated), total_reqs, total_fail,
             args.seed, elapsed))

    cli_ok = True
    if not args.skip_cli:
        cli_rng = random.Random(args.seed ^ 0x0C11C11)
        t0 = time.perf_counter()
        n_cli, fail_cli, cli_ok = cli_differential(
            rx_bin, args.cli_cases, cli_rng)
        print("CLI differential: %d cases, %d failed (%.2fs)"
              % (n_cli, fail_cli, time.perf_counter() - t0))
        if not cli_ok:
            total_fail += fail_cli

    if total_fail:
        print("differential tests FAILED (%d mismatches)" % total_fail)
        return 1
    print("differential tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
