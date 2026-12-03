#!/usr/bin/env python3
"""GT3 Revisited's commits since .upstream-base that touch files this engine kept.

    python3 -I tools/upstream.py            list them (fetches the `upstream` remote first)
    python3 -I tools/upstream.py apply SHA  apply one, only its changes to our files (git am -3)
    python3 -I tools/upstream.py done SHA   record SHA as the new base once everything up to it is taken

The engine keeps GT3 Revisited's file paths, so an upstream commit's changes to those files
apply here as they are. docs/UPSTREAM.md has the rules.
"""
import os, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BASE_FILE = os.path.join(ROOT, ".upstream-base")


def git(*args, input=None):
    return subprocess.run(["git", "-C", ROOT, *args], check=True, capture_output=True, text=True, input=input).stdout


def kept_paths():
    # Our tracked files that upstream also has (files of our own are not upstream's).
    ours = git("ls-files").split()
    theirs = set(git("ls-tree", "-r", "--name-only", "upstream/master").split())
    return [p for p in ours if p in theirs]


def main():
    base = open(BASE_FILE).read().strip()
    cmd = sys.argv[1] if len(sys.argv) > 1 else "list"
    if cmd == "list":
        git("fetch", "-q", "upstream")
        paths = kept_paths()
        log = git("log", "--reverse", "--format=%h %ad %s", "--date=short", f"{base}..upstream/master", "--", *paths)
        print(log or "nothing new upstream for our files")
    elif cmd == "apply":
        sha = sys.argv[2]
        patch = git("format-patch", "-1", "--stdout", sha, "--", *kept_paths())
        if not patch.strip():
            print("that commit touches none of our files")
            return
        subprocess.run(["git", "-C", ROOT, "am", "-3"], input=patch, text=True, check=True)
    elif cmd == "done":
        sha = git("rev-parse", sys.argv[2]).strip()
        open(BASE_FILE, "w").write(sha + "\n")
        print("base is now", sha)
    else:
        print(__doc__)
        sys.exit(2)


if __name__ == "__main__":
    main()
