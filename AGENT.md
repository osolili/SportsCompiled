# Agent notes

Coding-agent context lives in this file. Commit messages stay free of agent names, tool emails, and `Co-Authored-By` trailers. Commits use the author name and email configured inside this repository.

## Original brief

Build a native PC port of Wii Sports using static recompilation. Once the major heavy lifting for the core port is done, add support for using a smartphone over LAN as a Wii Remote, compatible with standard DSU / Cemuhook phone apps such as WiiMoteDSU.

Start by researching what open-source Wii static recompilation and Wii Sports tooling already exists (such as `patchzyy/wiicompiled`, `redluigi323/ResortCompiled`, `doldecomp/ogws`, and others) and figure out what actually needs to be built.

Git and GitHub:

- Keep a strict `.gitignore` so copyrighted game files (ISOs, WBFS, DOLs, extracted assets) and local secrets are never committed.
- Review the staged diff, then commit with `TZ=UTC` and push progress to the configured GitHub remote.
- Never add `Co-Authored-By` trailers, agent or AI names, or tool emails to git commits. Use only this repository's local git author config. Keep agent attribution and context in markdown, in this file.

## Decisions

- The GitHub repository is public. The person stays pseudonymous. Commits use the GitHub noreply address set in this repo's local git config, not a personal inbox. Git is set so it will not guess an author from the machine account.
- The repository name is **SportsCompiled**. It is the Wii Sports sibling of Wiicompiled and ResortCompiled. The working folder on disk does not have to match.
- This directory is the git root.
- The disc image lives outside the git root. `.gitignore` also rejects disc images, DOLs, extracted assets, `third_party/`, `work/`, build output, and secrets, in case a copy is placed inside the tree.
- Upstream projects are not copied into this repository. Setup, when written, clones them at pinned commits into gitignored `third_party/`. Pins go in `deps.lock`. Changes we write against those tools go in `patches/`. A separate fork is only for a large change we have to maintain ourselves.
- Generated translation output and extracted game files stay in `work/` and are not committed.
- GitHub Pages, wikis, discussions, projects, and Actions stay off until something here needs them. Secret scanning and push protection stay on for supported credentials. Local [publication checks](docs/publication.md) help catch accidental additions of game data; GitHub secret scanning does not check for game data.

## What a push sends

A push sends commits. A commit contains the files that were explicitly added. Untracked files and files matched by `.gitignore` stay on the machine. A public repository keeps every committed file in history, including files removed by a later commit. Deleting a file from the latest tree does not remove it from old commits.
