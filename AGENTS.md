# Notes for coding agents

You are welcome to work on this store. This file is for you, whichever model
or tool you are; people should start with [CONTRIBUTING.md](./CONTRIBUTING.md),
which applies to you too.

## Where you are

This is Tare Store, the software store of [Tare](https://github.com/tare-OS/tare),
a GNOME distribution built on Debian testing. It is written in C with GLib,
GTK 4 and libadwaita, and built with Meson. It is a fork of Software Next,
which is a fork of GNOME Software, and it follows neither:

- It is for Debian and distributions made from it, and for nothing else.
  Don't add code, tests or documentation for another distribution or package
  format, and don't bring back what was removed for that reason (the README
  lists it).
- Its work goes nowhere else. Never open issues or merge requests on
  `GNOME/gnome-software` or on Software Next's project, and never push
  there. The project is `github.com/mordilloSan/tare-store`.
- The code is on `main`. A release is prepared on a branch `dev/vX.Y.Z`,
  made with `gh release-flow start-dev`, and reaches `main` through a pull
  request whose merge publishes the release. Work on the release branch in
  progress, or on a topic branch from it.
- A release attaches the store's source archive, `tare-store-X.Y.Z.tar.xz`,
  which `make dist` writes from the last commit. Tare builds its packages
  from that archive. The version in `meson.build` is the release's: on a
  release branch `make check` fails until the two agree.

## Read first

- [README.md](./README.md): what the store is, what was removed, and what it
  is meant to do.
- [ARCHITECTURE.md](./ARCHITECTURE.md): the core, before you touch `lib/`
  or a page. [doc/store-views.md](./doc/store-views.md) says which piece a
  page uses. It was written for Software Next and still names plugins that
  are gone.
- [tests/flows/README.md](./tests/flows/README.md): the flow tests.

## Rules of the code

- App state lives in `GsStore` (`lib/gs-store.c`), written only on the main
  thread, once per frame. Messages are in `lib/gs-msg.h`; `lib/gs-state.c`
  applies them. A plugin reports what it found as a message at the end of its
  job. A page reads the store through `GsQueryView`, `GsResultModel` and
  handles, and never changes a `GsApp` itself.
- Never call something that blocks on the main thread: file or network I/O,
  parsing large files, loading certificates.
  [CHANGES-IN-THE-FORK.md](./CHANGES-IN-THE-FORK.md) lists, under Speed, the
  cases already moved off it; don't bring one back.
- Speed comes first. Don't trade it for memory or tidiness. If a change
  touches startup, categories, the details page, search or scrolling, say so
  in its description. Nothing measures speed automatically here.
- Match the file you are in: GNOME C style with tabs, its names, its
  comment density. Comments explain why. No commented-out code, no TODOs you
  could do now.

## Checking your work

- What the build needs, on Tare or Debian testing:
  `ln -s build-aux/debian debian && sudo apt build-dep . ; rm debian`.
- Build: `meson setup -Dui_trace=true --prefix $PWD/install build` then
  `ninja -C build install`. Turn off plugins the machine can't run
  (`-Dpackagekit=false` where PackageKit is missing, for example).
- Run it: `make dev` builds, empties `install/`, installs into it and starts
  the store in place of the one that is running, which it tells to quit: ask
  before you run it while they have a store open. It is the real session of
  the person you work for: what is installed or removed in it is installed
  or removed on their system. Pass arguments as `make dev ARGS=--verbose`.
- Unit tests: `meson test -C build`. On a Tare installation
  `remote-icon/cache`, `dummy/key-colors`, `flatpak/ref` and `flatpak/repo`
  fail before any change; compare with a build of the commit you started
  from.
- Flow tests, headless (needs `mutter`):
  `tests/flows/run.sh --headless --log <dir> --all`, or name flows such as
  `f3 f7`. No pipeline runs them; run the ones your change touches
  yourself. A user-visible fix gets a new flow that fails without it.
- Lints: `make check` runs shellcheck on the scripts and validates the
  metainfo and the desktop files. The Check workflow runs it on every pull
  request, and nothing else: no pipeline builds the store or runs a test.
- Report what you ran and its result. If a test fails, say so with the
  output; if you skipped one, say that. Don't call something fixed that you
  haven't seen fixed.
- Figures about speed or memory name the exact test case: steps, read
  points, runs, build and machine.

## Commits and pushes

- Conventional Commits, as the commits since the split from Software Next:
  `type(scope): subject`, with an imperative subject of at most 72
  characters, e.g. `refactor: remove plugins for distros other than Debian`.
  Body: plain sentences on what was wrong, what the user saw, and what
  changes. One change per commit.
- No `Co-Authored-By` or "Generated with" lines in commits or pull
  requests. Use the git identity the person you work for set up.
- Commit and push only when the person you work for asks.
- Never tag or publish a release by hand: the release workflow does both
  when a release pull request is merged. Merge one only when asked.
- Don't force-push, rewrite published history, or delete branches without
  the go-ahead of the person you work for.

## Elsewhere

- A bug found here that GNOME Software or Software Next has too is fixed
  here and goes in an issue of this project. Don't report it to them.
- Don't post about the store on GNOME's Discourse, Matrix or GitLab.
