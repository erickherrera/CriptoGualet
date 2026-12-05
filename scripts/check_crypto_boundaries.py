#!/usr/bin/env python3
"""Fail CI when feature code bypasses the centralized crypto/transport layers.

The allowlists are deliberately small. A new algorithm or transport library
must be added to the approved module and its tests, not called directly from
wallet, UI, or blockchain feature code.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path

# Files that are allowed to use each low-level API. Paths are relative to the
# repository root and use forward slashes.
ALLOWED = {
    "cpr": {"backend/blockchain/TransportSecurity.cpp"},
    "libcurl": {"backend/blockchain/TransportSecurity.cpp"},
    "openssl": {"backend/core/Crypto.cpp", "backend/utils/SharedSymbols.cpp"},
    "bcrypt": {
        "backend/core/Crypto.cpp",
        "backend/core/CryptoPolicy.cpp",
        "backend/database/src/DatabaseManager.cpp",
        "backend/utils/SharedSymbols.cpp",
    },
    "cryptoapi-rng": {"backend/utils/SharedSymbols.cpp"},
    "secp256k1": {"backend/core/Crypto.cpp"},
    "sqlcipher-key": {"backend/database/src/DatabaseManager.cpp"},
}

RULES = [
    ("cpr", re.compile(r"\bcpr::")),
    ("libcurl", re.compile(r"\bcurl_easy_")),
    ("openssl", re.compile(r"\b(?:EVP_|OPENSSL_|RAND_|HMAC\s*\()")),
    ("bcrypt", re.compile(r"\bBCrypt")),
    ("cryptoapi-rng", re.compile(r"\bCryptGenRandom\b")),
    ("secp256k1", re.compile(r"\bsecp256k1_")),
    ("sqlcipher-key", re.compile(r"\bsqlite3_key\b")),
]

SCAN_ROOTS = ("backend", "frontend", "src")
SOURCE_SUFFIXES = {".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".hxx"}
LEGACY_EXCEPTIONS = {"backend/utils/SharedSymbols.cpp"}


def iter_sources(root: Path):
    for scan_root in SCAN_ROOTS:
        base = root / scan_root
        if not base.exists():
            continue
        for path in base.rglob("*"):
            if path.is_file() and path.suffix.lower() in SOURCE_SUFFIXES:
                yield path


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument(
        "--root",
        type=Path,
        default=Path(__file__).resolve().parent.parent,
        help="Repository root (default: parent of scripts/)",
    )
    args = parser.parse_args()
    root = args.root.resolve()

    violations = []
    legacy_hits = 0
    for path in iter_sources(root):
        relative = path.relative_to(root).as_posix()
        for line_number, line in enumerate(path.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            for rule_name, pattern in RULES:
                if not pattern.search(line):
                    continue
                allowed = ALLOWED.get(rule_name, set())
                if relative in allowed:
                    if relative in LEGACY_EXCEPTIONS:
                        legacy_hits += 1
                    continue
                violations.append((relative, line_number, rule_name, line.strip()))
                break

    if violations:
        print("Cryptographic boundary violations:", file=sys.stderr)
        for relative, line_number, rule_name, line in violations:
            print(f"  {relative}:{line_number}: [{rule_name}] {line}", file=sys.stderr)
        print(
            "\nRoute primitives through Crypto/CryptoPolicy or TransportSecurity, "
            "or add the file to the reviewed allowlist.",
            file=sys.stderr,
        )
        return 1

    print("Cryptographic boundaries OK.")
    if legacy_hits:
        print(
            f"Note: {legacy_hits} legacy reference(s) remain in "
            "backend/utils/SharedSymbols.cpp; do not add new callers.",
        )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
