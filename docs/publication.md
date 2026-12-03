# Publishing safely

The GitHub repository is public; anyone can read its commits and keep copies.
The owner's real address must stay out of commit metadata. Use an alias and
the exact ID-based `noreply` address from GitHub's Emails settings in the
repository's local `user.name` and `user.email`. Use `TZ=UTC git commit ...`
to avoid including your current UTC offset in future commits.

Keep the disc image outside the repository. Keep extracts, generated C++,
and binaries built from the disc in ignored `work/`. Never publish them in
commits, releases, issues, or build artifacts. Don't upload debug logs or
configs containing private paths, credentials, or other identifying details.

## Local safeguards

From a trusted checkout, enable the versioned hooks once per clone (Git and
Python 3 required):

```sh
git config --local core.hooksPath .githooks
```

The hooks check staged and outgoing commit trees for ignored paths (including
case variants), non-regular entries such as symlinks/submodules, and files over
2 MiB. They require GitHub noreply emails and the commit hook enforces the
repository's local author and committer identity. The push hook also rejects
`Co-Authored-By` trailer lines and checks every commit newly reachable from
each pushed branch tip. This repo doesn't use Git LFS or publish tags yet.

Hooks are local and bypassable. The tree check uses the checkout's ignore
rules and cannot recognize game bytes or secrets hidden inside an ordinary
file. GitHub secret scanning and push protection are a backstop for supported
credentials, not a check for copyrighted data or personal information. Before
committing and pushing, review what will be published:

```sh
git diff --cached --stat
git diff --cached
git log origin/main..HEAD --format=fuller
```

If a credential ever reaches GitHub, revoke or rotate it first. Deleting a
file in a later commit does not remove copies from earlier history or forks.
