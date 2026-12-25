#!/usr/bin/env python3
"""Curated CLI behavior tests for mini-regex (options, prefixes, exit codes).

Usage: python3 tests/test_cli.py   (RX_BIN overrides the binary path)
"""
import os
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
RX = os.path.abspath(os.environ.get("RX_BIN",
                                    os.path.join(HERE, "..", "mini-regex")))

checks = 0
failures = 0


def check(cond, label, detail=""):
    global checks, failures
    checks += 1
    if not cond:
        failures += 1
        print("FAIL: %s%s" % (label, (" -- " + detail) if detail else ""))


def run(args, data=None, cwd=None):
    return subprocess.run([RX] + args, input=data, stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE, cwd=cwd, timeout=30)


def expect(label, args, data=None, rc=None, out=None, err_contains=None,
           cwd=None):
    p = run(args, data, cwd)
    ok = True
    detail = []
    if rc is not None and p.returncode != rc:
        ok = False
        detail.append("rc=%r want %r" % (p.returncode, rc))
    if out is not None and p.stdout != out:
        ok = False
        detail.append("stdout=%r want %r" % (p.stdout, out))
    if err_contains is not None and err_contains not in p.stderr:
        ok = False
        detail.append("stderr=%r missing %r" % (p.stderr[:300], err_contains))
    if err_contains is None and p.stderr not in (b"", None) and rc == 0:
        # Successful runs should not print diagnostics.
        ok = False
        detail.append("unexpected stderr=%r" % (p.stderr[:200],))
    check(ok, label, "; ".join(detail))


def main():
    # --help / --version
    p = run(["--help"])
    check(p.returncode == 0 and p.stdout.startswith(b"Usage: mini-regex"),
          "--help exits 0 with usage", repr(p.stdout[:60]))
    check(b"-o" in p.stdout and b"--version" in p.stdout and p.stderr == b"",
          "--help mentions options")
    p = run(["--help", "ignored", "args"])
    check(p.returncode == 0 and p.stdout.startswith(b"Usage:"),
          "--help ignores following arguments")
    expect("--version", ["--version"], rc=0, out=b"mini-regex 1.0.0\n")

    # Argument errors: exit status 2 with a diagnostic on stderr.
    expect("no arguments", [], rc=2, out=b"", err_contains=b"missing PATTERN")
    expect("flags but no pattern", ["-i", "-n"], rc=2, out=b"",
           err_contains=b"missing PATTERN")
    expect("unknown long option", ["--nope", "a"], rc=2, out=b"",
           err_contains=b"unrecognized option")
    expect("unknown short option", ["-z", "a"], rc=2, out=b"",
           err_contains=b"invalid option")
    expect("clustered unknown option", ["-iz", "a"], rc=2, out=b"",
           err_contains=b"invalid option")
    expect("-e without argument", ["-e"], rc=2, out=b"",
           err_contains=b"requires an argument")
    expect("second -e rejected", ["-e", "a", "-e", "b"], rc=2, out=b"",
           err_contains=b"only one pattern")
    expect("-o with -v rejected", ["-o", "-v", "a"], rc=2, out=b"",
           err_contains=b"mutually exclusive")
    expect("clustered -vo rejected", ["-vo", "a"], rc=2, out=b"",
           err_contains=b"mutually exclusive")
    expect("invalid regex unclosed group", ["("], data=b"a\n", rc=2, out=b"",
           err_contains=b"invalid pattern at offset 0")
    expect("invalid regex nothing to repeat", ["*a"], data=b"a\n", rc=2,
           out=b"", err_contains=b"nothing to repeat")
    expect("invalid regex repeat range", ["a{3,2}"], data=b"a\n", rc=2,
           out=b"", err_contains=b"invalid repetition range")
    expect("invalid regex bad escape", ["\\q"], data=b"q\n", rc=2, out=b"",
           err_contains=b"bad escape")
    expect("unsupported lookahead", ["(?=a)", "a"], rc=2, out=b"",
           err_contains=b"unsupported")

    # Basic stdin matching.
    expect("simple match", ["b"], data=b"abc\ndef\n", rc=0, out=b"abc\n")
    expect("no match", ["zzz"], data=b"abc\ndef\n", rc=1, out=b"")
    expect("empty stdin no match", ["a"], data=b"", rc=1, out=b"")
    expect("empty pattern selects every line", [""], data=b"a\n\nb", rc=0,
           out=b"a\n\nb\n")
    expect("empty pattern empty stdin", [""], data=b"", rc=1, out=b"")
    expect("stdin dash operand", ["b", "-"], data=b"abc\nxyz\n", rc=0,
           out=b"abc\n")

    # Flags.
    expect("-i", ["-i", "hello"], data=b"HELLO\nworld\nhello\n", rc=0,
           out=b"HELLO\nhello\n")
    expect("-v", ["-v", "a"], data=b"abc\nxyz\nbcd\n", rc=0,
           out=b"xyz\nbcd\n")
    expect("-v no selected lines", ["-v", "a"], data=b"abc\n", rc=1, out=b"")
    expect("-n", ["-n", "b"], data=b"abc\nxyz\nbbb\n", rc=0,
           out=b"1:abc\n3:bbb\n")
    expect("-c stdin", ["-c", "a"], data=b"abc\nxyz\ncat\n", rc=0, out=b"2\n")
    expect("-c with -n ignores line numbers", ["-c", "-n", "a"],
           data=b"abc\nxyz\ncat\n", rc=0, out=b"2\n")
    expect("-c precedence over -o", ["-c", "-o", "a"], data=b"aa\n", rc=0,
           out=b"1\n")
    expect("-c no match still prints zero", ["-c", "z"], data=b"abc\n", rc=1,
           out=b"0\n")
    expect("-q match", ["-q", "a"], data=b"abc\n", rc=0, out=b"")
    expect("-q no match", ["-q", "z"], data=b"abc\n", rc=1, out=b"")
    expect("-q precedence over -c", ["-q", "-c", "-n", "a"], data=b"abc\n",
           rc=0, out=b"")
    expect("-o", ["-o", "a+"], data=b"baaa caa\n", rc=0,
           out=b"aaa\naa\n")
    expect("-o -n -i", ["-o", "-n", "-i", "ab"],
           data=b"xABab\nAB\n", rc=0, out=b"1:AB\n1:ab\n2:AB\n")
    expect("-o skips empty matches", ["-o", "a*"], data=b"ba\n", rc=0,
           out=b"a\n")
    expect("-o lazy pattern yields non-empty matches", ["-o", "a*?"],
           data=b"aa\n", rc=0, out=b"a\na\n")
    expect("-o empty-only matches still exit 0", ["-o", "^"], data=b"abc\n",
           rc=0, out=b"")
    expect("-o no match", ["-o", "z+"], data=b"abc\n", rc=1, out=b"")
    expect("-m anchors per line", ["-m", "^b$"], data=b"a\nb\n", rc=0,
           out=b"b\n")
    expect("plain anchors per line", ["^b$"], data=b"a\nb\n", rc=0,
           out=b"b\n")
    expect("-s accepted", ["-s", "a.b"], data=b"axb\nayb\n", rc=0,
           out=b"axb\nayb\n")
    expect("-s does not join lines", ["-s", "a.b"], data=b"a\nb\n", rc=1,
           out=b"")
    expect("clustered -inv", ["-inv", "abc"],
           data=b"ABC\nabc\nxbc\n", rc=0, out=b"3:xbc\n")
    expect("-e separate", ["-e", "b"], data=b"abc\nxyz\n", rc=0, out=b"abc\n")
    expect("-e inline", ["-eb"], data=b"abc\nxyz\n", rc=0, out=b"abc\n")
    expect("-e pattern starting with dash", ["-e", "-a"],
           data=b"x-a\nb\n", rc=0, out=b"x-a\n")
    expect("-e with flags", ["-in", "-e", "b"],
           data=b"abc\nxyz\nB\n", rc=0, out=b"1:abc\n3:B\n")
    expect("-- ends options", ["--", "-x"], data=b"-x\nx\n", rc=0, out=b"-x\n")
    expect("-- with pattern containing dash", ["--", "a-b", "-"],
           data=b"a-b\nab\n", rc=0, out=b"a-b\n")

    with tempfile.TemporaryDirectory(prefix="mr-cli-tests-") as td:
        files = {
            "f0": b"alpha\nbeta\n",
            "f1": b"beta\ngamma",  # no trailing newline
            "f2": b"",              # empty file: zero lines
            "f3": b"\n",            # one empty line
            "f4": b"abc\r\ndef\r\n",  # CRLF: '\r' stays in the line
            "f5": b"a\x00b\nxx\n",  # NUL byte inside a line
        }
        for name, data in files.items():
            with open(os.path.join(td, name), "wb") as fh:
                fh.write(data)

        expect("single file has no prefix", ["beta", "f0"], rc=0,
               out=b"beta\n", cwd=td)
        expect("multi file prefix with -n", ["-n", "beta", "f0", "f1"],
               rc=0, out=b"f0:2:beta\nf1:1:beta\n", cwd=td)
        expect("multi file -c", ["-c", "beta", "f0", "f1", "f2"],
               rc=0, out=b"f0:1\nf1:1\nf2:0\n", cwd=td)
        expect("single file -c", ["-c", "beta", "f0"], rc=0, out=b"1\n",
               cwd=td)
        expect("multi file -o with prefix", ["-o", "a", "f0", "f1"],
               rc=0,
               out=b"f0:a\nf0:a\nf0:a\nf1:a\nf1:a\nf1:a\n", cwd=td)
        expect("multi file -o -n -i", ["-o", "-n", "-i", "A", "f0"],
               rc=0, out=b"1:a\n1:a\n2:a\n", cwd=td)
        expect("empty file no match", ["x", "f2"], rc=1, out=b"", cwd=td)
        expect("empty file -c", ["-c", "x", "f2"], rc=1, out=b"0\n", cwd=td)
        expect("final line without newline", ["gamma", "f1"], rc=0,
               out=b"gamma\n", cwd=td)
        expect("final line without newline -n", ["-n", "gamma", "f1"], rc=0,
               out=b"2:gamma\n", cwd=td)
        expect("empty line file", ["-n", "^$", "f3"], rc=0, out=b"1:\n",
               cwd=td)
        expect("empty line does not match dot", ["-n", ".", "f3"], rc=1,
               out=b"", cwd=td)
        expect("CRLF keeps CR: ^abc$ fails", ["^abc$", "f4"], rc=1, out=b"",
               cwd=td)
        expect("CRLF keeps CR: abc\\r$ matches", ["-n", "abc\\r$", "f4"],
               rc=0, out=b"1:abc\r\n", cwd=td)
        expect("CRLF normal output appends newline", ["-n", ".", "f4"],
               rc=0, out=b"1:abc\r\n2:def\r\n", cwd=td)
        expect("NUL in input count", ["-c", "a.b", "f5"], rc=0, out=b"1\n",
               cwd=td)
        expect("NUL in input raw output", ["a.b", "f5"], rc=0,
               out=b"a\x00b\n", cwd=td)
        expect("NUL in input -o", ["-o", "a.b", "f5"], rc=0,
               out=b"a\x00b\n", cwd=td)

        # Multiple operands, including stdin "-": names are prefixed.
        expect("stdin mixed with a file", ["-n", "beta", "-", "f1"],
               data=b"zz\nbeta\n", rc=0,
               out=b"-:2:beta\nf1:1:beta\n", cwd=td)

        # Missing files: diagnostics, other files still processed, exit 2.
        p = run(["-n", "beta", "f0", "missing", "f1"], cwd=td)
        check(p.returncode == 2 and
              p.stdout == b"f0:2:beta\nf1:1:beta\n" and
              b"missing" in p.stderr and b"No such file" in p.stderr,
              "missing file among inputs exits 2",
              "rc=%r out=%r err=%r" % (p.returncode, p.stdout, p.stderr[:200]))
        expect("only missing file", ["a", "missing"], rc=2, out=b"",
               err_contains=b"missing", cwd=td)
        expect("missing file with no match", ["zzz", "f0", "missing"], rc=2,
               out=b"", err_contains=b"missing", cwd=td)
        expect("-q ignores missing file after match", ["-q", "beta", "f0", "missing"],
               rc=0, out=b"", cwd=td)
        expect("-q exits 0 when match follows an error",
               ["-q", "beta", "missing", "f0"], rc=0, out=b"",
               err_contains=b"missing", cwd=td)
        expect("-q no match with error exits 2",
               ["-q", "zzz", "missing", "f0"], rc=2, out=b"",
               err_contains=b"missing", cwd=td)
        p = run(["a", td], cwd=td)
        check(p.returncode == 2 and p.stdout == b"",
              "directory operand is an error",
              "rc=%r out=%r err=%r" % (p.returncode, p.stdout, p.stderr[:200]))

    print("CLI tests: %d checks, %d failures" % (checks, failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
