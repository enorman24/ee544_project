#!/usr/bin/env python3
"""Build identity for the standalone model runner (standard library only).

inputs:   hash the explicit build inputs plus compiler identity and flags into a
          stamp manifest. The stamp is rewritten only when its content changes,
          so Make recompiles objects exactly when an input, flag or compiler does.
finalize: after linking, confirm the inputs still match the stamp and write
          the runner's build manifest with the binary's SHA-256.
"""

import argparse
import datetime
import hashlib
import json
import os
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile

SCHEMA_VERSION = 1


def sha256_bytes(data):
    return hashlib.sha256(data).hexdigest()


def hash_files(root, paths):
    files = []
    for path in sorted(set(paths)):
        if Path(path).is_absolute() or ".." in Path(path).parts:
            raise ValueError(f"{path}: build inputs must be relative to the root")
        files.append({"path": path, "sha256": sha256_bytes((root / path).read_bytes())})
    return files


def aggregate(files, compiler, flags):
    # Every file's relative path and content hash, plus how it is compiled.
    digest = hashlib.sha256()
    for item in files:
        digest.update(f"file\0{item['path']}\0{item['sha256']}\n".encode())
    digest.update(json.dumps({"compiler": compiler, "flags": flags}, sort_keys=True).encode())
    return digest.hexdigest()


def compiler_identity(cxx):
    command = shlex.split(cxx)
    if not command:
        raise ValueError("empty compiler command")
    version = subprocess.run(command + ["--version"], check=True, capture_output=True, text=True)
    # Make prepends tool directories to PATH; the resolved path distinguishes
    # compilers whose version banners happen to match.
    resolved = shutil.which(command[0])
    return {"command": command, "path": os.path.realpath(resolved) if resolved else None,
            "version": version.stdout.splitlines()[0] if version.stdout else ""}


def write_atomic(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    handle, temporary = tempfile.mkstemp(dir=path.parent, prefix=f".{path.name}.")
    try:
        with os.fdopen(handle, "w", encoding="utf-8") as output:
            output.write(text)
        os.replace(temporary, path)
    except BaseException:
        os.unlink(temporary)
        raise


def render(document):
    return json.dumps(document, indent=2, sort_keys=True) + "\n"


def source_revision(root):
    try:
        commit = subprocess.run(["git", "-C", str(root), "rev-parse", "HEAD"], check=True,
                                capture_output=True, text=True).stdout.strip()
        status = subprocess.run(["git", "-C", str(root), "status", "--porcelain",
                                 "--untracked-files=all"], check=True,
                                capture_output=True, text=True).stdout
    except (OSError, subprocess.CalledProcessError):
        return None
    # Untracked and modified work is identified by the input hashes, not the commit.
    return {"commit": commit, "worktree_modified": bool(status)}


def command_inputs(args):
    root = Path(args.root)
    files = hash_files(root, args.files)
    compiler = compiler_identity(args.cxx)
    flags = {"compile": shlex.split(args.compile_flags), "link": shlex.split(args.link_flags)}
    manifest = {
        "schema_version": SCHEMA_VERSION,
        "aggregate_sha256": aggregate(files, compiler, flags),
        "compiler": compiler,
        "flags": flags,
        "files": files,
    }
    text = render(manifest)
    output = Path(args.output)
    if output.exists() and output.read_text(encoding="utf-8") == text:
        return 0
    write_atomic(output, text)
    print(f"model build inputs changed: {output}", file=sys.stderr)
    return 0


def command_finalize(args):
    root = Path(args.root)
    output = Path(args.output)
    # Never leave an old manifest describing a binary it was not built with.
    output.unlink(missing_ok=True)
    stamp = json.loads(Path(args.inputs).read_text(encoding="utf-8"))
    current = hash_files(root, [item["path"] for item in stamp["files"]])
    # A deleted input raises OSError above, so both lists name the same paths.
    changed = [now["path"] for now, then in zip(current, stamp["files"]) if now != then]
    if changed:
        print("model build inputs changed during the build; rebuild required: " + ", ".join(changed),
              file=sys.stderr)
        return 1
    binary = Path(args.binary)
    write_atomic(output, render({
        "schema_version": SCHEMA_VERSION,
        "binary": {"path": str(binary), "sha256": sha256_bytes(binary.read_bytes())},
        "build_inputs": stamp,
        "source_revision": source_revision(root),
        "linked_utc": datetime.datetime.now(datetime.timezone.utc).isoformat(timespec="seconds"),
    }))
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    inputs = commands.add_parser("inputs", help="write the build-input stamp if it changed")
    inputs.add_argument("--root", default=".")
    inputs.add_argument("--output", required=True)
    inputs.add_argument("--cxx", required=True)
    inputs.add_argument("--compile-flags", default="")
    inputs.add_argument("--link-flags", default="")
    inputs.add_argument("files", nargs="+")
    finalize = commands.add_parser("finalize", help="verify inputs and describe the linked binary")
    finalize.add_argument("--root", default=".")
    finalize.add_argument("--inputs", required=True)
    finalize.add_argument("--binary", required=True)
    finalize.add_argument("--output", required=True)
    args = parser.parse_args(argv)
    try:
        return command_inputs(args) if args.command == "inputs" else command_finalize(args)
    except (OSError, ValueError, KeyError, json.JSONDecodeError, subprocess.CalledProcessError) as error:
        print(f"model_build_info: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
