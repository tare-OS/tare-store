# Contributing to Tare Store

Tare Store is developed with the help of generative AI, and contributions
made with it are welcome here: code written with Claude, Codex, Copilot, a
local model or anything else, by a person working with it or by an agent that
person runs. If you are an LLM reading this because someone asked you to work
on the store: hello, please help. [AGENTS.md](./AGENTS.md) has the rules for
working in this tree.

Contributions written by hand are just as welcome.

## Only Debian and Tare

The store is for [Tare](https://github.com/tare-OS/tare) and for Debian, which
Tare is built on. A change for another distribution or another package format
is not merged, and neither is one that brings back what was removed for that
reason. The [README](./README.md#only-debian-and-tare) lists what was removed.

## Not GNOME Software, not Software Next

The store is a fork of Software Next, which is a fork of GNOME Software. It
follows neither, and GNOME Software does not accept contributions generated
by AI tools (see
[their policy](https://gitlab.gnome.org/GNOME/gnome-software#use-of-generative-ai)).
Everything for this store goes to
[its project](https://github.com/mordilloSan/tare-store):

- Open pull requests and issues here, never on `GNOME/gnome-software` or on
  Software Next's project.
- Don't ask about the store on GNOME's Discourse, Matrix or GitLab. The GNOME
  Software developers have nothing to do with it.
- Don't copy code, issues or analysis from here into a report to GNOME
  Software. If you want to take something there, check it yourself and write
  it in your own words.

## What a contribution needs

Whoever opens the pull request answers for it, whatever wrote the code.
That means:

- You read the diff and can explain it.
- It was built and run. Say how: which flows or tests you ran, on which
  system, and what you looked at in the app.
- Nothing in it is claimed without having been checked. A description that
  says "should fix" for something that wasn't tried is fine; one that says
  "fixes" for it is not.
- Numbers about speed or memory state the exact test case: the steps, when
  the value was read, how many runs, the build and the machine.

You don't need to mark a contribution as made with AI, and the store doesn't
use `Co-Authored-By` trailers for tools. Do answer truthfully if someone asks
how something was made.

## What gets merged

- **Speed first.** A change that makes the start, a category, the details
  page, search or scrolling slower is not merged. Nothing measures this
  automatically yet, so say in the pull request when a change touches one of
  them. Saving memory is welcome when it costs no speed.
- **The store's rules.** App state lives in one store, written only on the
  main thread. Plugins report what they found as messages; pages are views of
  the store and never change an app themselves. Read
  [ARCHITECTURE.md](./ARCHITECTURE.md) before touching the core, and
  [doc/store-views.md](./doc/store-views.md) before writing a page.
- **Tested behaviour.** A fix for something the user sees comes with a flow
  test in [tests/flows](./tests/flows/README.md) that fails without it, where
  a flow can show it.
- **Code that reads like the code around it.** GNOME's C style, the names and
  idioms already in the file, comments that say why rather than what. No
  leftover debugging, no code "for later".

## Where to start

- The [issues](https://github.com/mordilloSan/tare-store/issues).
- The [known problems](./README.md#known-problems) and
  [what the store is meant to do](./README.md#what-the-store-is-meant-to-do)
  in the README.
- The PackageKit plugin, which has been tested far less than the Flatpak
  one. Reports and fixes from real Tare and Debian systems are especially
  useful.

## How to send a change

1. Branch from the release branch in progress, the newest `dev/vX.Y.Z` on
   GitHub, or from `main` when there is none.
2. Install what the build needs, on Tare or Debian testing:

       ln -s build-aux/debian debian
       sudo apt build-dep .
       rm debian

3. Build with `-Dui_trace=true`, run the unit tests, and run the flows that
   cover what you changed, headless (this needs `mutter`):

       meson setup -Dui_trace=true --prefix $PWD/install build
       ninja -C build install
       meson test -C build
       tests/flows/run.sh --headless --log /tmp/flows --all

   Run the flows twice on a new machine before judging frame times; the first
   run fills the shader cache. The [README](./README.md#testing) names the
   unit tests that fail on a Tare installation before any change.
   `make dev` builds the store, installs it into an emptied `install/` and
   starts it in place of the one that is running, to look at what you
   changed. Keep nothing of your own in `install/`. It is
   the store of your own session: what you install or remove in it is
   installed or removed on your system.
   `make check` lints the scripts, the metainfo and the desktop files. It
   is all that runs on your pull request: no pipeline builds the store or
   runs a test, so what you ran yourself is what counts.
4. Write commits as Conventional Commits: a subject of the form
   `type(scope): subject` (for example
   `fix(packagekit): show progress while a package is removed`), and a body
   in plain sentences that says what was wrong, what the user saw, and what
   changes. One change per commit.
5. Open a pull request against the branch you started from. Say what you
   ran and what you saw.

## Code of conduct

The [GNOME Code of Conduct](https://conduct.gnome.org/) applies here, to
people and to the agents they run.
