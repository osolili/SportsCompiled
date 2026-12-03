#!/usr/bin/env python3
"""Local Git hooks for catching accidental publication of private files."""

import os
import re
import subprocess
import sys


MAX_BLOB_SIZE = 2 * 1024 * 1024
NOREPLY = re.compile(rb"[0-9]+\+[A-Za-z0-9-]+@users\.noreply\.github\.com")
OID = re.compile(rb"(?:[a-f0-9]{40}|[a-f0-9]{64})")
COAUTHOR = re.compile(rb"(?im)^[ \t]*co-authored-by[ \t]*:")


class PublicationError(Exception):
    pass


def git(*args, data=None, allowed=(0,)):
    result = subprocess.run(
        ["git", "--no-replace-objects", *args], input=data, capture_output=True
    )
    if result.returncode not in allowed:
        detail = os.fsdecode(result.stderr).strip()
        raise PublicationError(f"Git {args[0]} failed: {detail}")
    return result.stdout


def check_tree(tree):
    paths = []
    for entry in git("ls-tree", "-r", "-l", "-z", tree).split(b"\0"):
        if not entry:
            continue
        meta, path = entry.split(b"\t", 1)
        mode, kind, _, size = meta.split()
        if kind != b"blob" or mode not in (b"100644", b"100755"):
            raise PublicationError(f"not a regular Git file: {os.fsdecode(path)!r}")
        if int(size) > MAX_BLOB_SIZE:
            raise PublicationError(f"file exceeds the 2 MiB limit: {os.fsdecode(path)!r}")
        paths.append(path)
    if paths:
        ignored = git(
            "-c", "core.ignoreCase=true", "check-ignore", "--no-index", "-z", "--stdin",
            data=b"\0".join(paths) + b"\0", allowed=(0, 1),
        )
        if ignored:
            path = ignored.split(b"\0", 1)[0]
            raise PublicationError(f"ignored path is tracked: {os.fsdecode(path)!r}")


def check_email(email):
    if not NOREPLY.fullmatch(email):
        raise PublicationError("author and committer must use GitHub's ID-based noreply address")


def check_staged():
    name = git("config", "--local", "--get", "user.name").removesuffix(b"\n")
    email = git("config", "--local", "--get", "user.email").removesuffix(b"\n")
    check_email(email)
    for role in ("GIT_AUTHOR_IDENT", "GIT_COMMITTER_IDENT"):
        ident = git("var", role)
        match = re.fullmatch(rb"([^\n]+) <([^<>]+)> \d+ [+-]\d{4}\n", ident)
        if not match or match.groups() != (name, email):
            raise PublicationError(f"{role} must match the repository's local Git identity")
    check_tree(git("write-tree").strip())


def check_push(lines):
    checked = set()
    for line in lines:
        fields = line.split()
        if len(fields) != 4:
            raise PublicationError("invalid pre-push input")
        _, local, ref, remote = fields
        if not OID.fullmatch(local) or not OID.fullmatch(remote):
            raise PublicationError("invalid pre-push object ID")
        if not local.strip(b"0"):  # A ref deletion publishes no objects.
            continue
        if not ref.startswith(b"refs/heads/"):
            raise PublicationError("only branch pushes are supported; tags require manual review")
        args = ["rev-list", local]
        if remote.strip(b"0") and git(
            "cat-file", "-t", remote, allowed=(0, 1, 128)
        ) == b"commit\n":
            args.append(b"^" + remote)
        for commit in git(*args).splitlines():
            if commit in checked:
                continue
            checked.add(commit)
            metadata = git("show", "-s", "--no-show-signature", "--format=%ae%x00%ce%x00%B", commit)
            author, committer, message = metadata.split(b"\0", 2)
            check_email(author)
            check_email(committer)
            if COAUTHOR.search(message):
                raise PublicationError("commit messages must not contain Co-Authored-By trailers")
            check_tree(commit)


def main():
    try:
        if sys.argv[1:] == ["staged"]:
            check_staged()
        elif sys.argv[1:] == ["push"]:
            check_push(sys.stdin.buffer)
        else:
            raise PublicationError("usage: check_publication.py staged|push")
    except (OSError, ValueError, PublicationError) as error:
        print(f"Publication check blocked this operation: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
