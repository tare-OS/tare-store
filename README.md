# Tare Store

Tare Store is the software store being built for
[Tare](https://github.com/tare-OS/tare), a GNOME desktop distribution built
on Debian testing. It finds, installs, updates and removes Debian packages and
Flatpak apps, and installs firmware updates.

> **This is not GNOME Software.** It is a fork of
> [Software Next](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next),
> which is itself an unofficial fork of
> [GNOME Software](https://gitlab.gnome.org/GNOME/gnome-software). Neither
> project makes or supports it. Report problems with it
> [here](https://github.com/tare-OS/tare-store/issues), not to them.

## Status

In development, and not yet part of Tare. Tare still ships Debian's GNOME
Software.

The app is called **Tare Store** in the launcher, its window title, its
About dialog and its metainfo. It keeps the ID `org.gnome.Software` and the
program name `gnome-software`, because the desktop opens that ID for app
details and search.

Its Debian package is `tare-store`: one package, which replaces the five of
Debian's GNOME Software and provides their names for the packages that depend
on them.

The translations were made for the name "Software". Their sentences still
apply, but they call the app by that name's translation, such as "Logiciels"
in French, until someone updates them. The European Portuguese one is up to
date.

The code is on `main`, and the next release is prepared on its release
branch, `dev/vX.Y.Z`. The store left Software Next's `next` branch at commit
`c00c21e5c` (version 51.1) and no longer follows it or GNOME Software. Its
own versions start at 1.0.0.

## Only Debian and Tare

The store is for Debian and distributions made from it. Everything for other
distributions has been removed from Software Next's code:

- The plugins for rpm-ostree, Fedora's language packs and release list,
  Endless's updater, openSUSE's release list, Snap and systemd-sysupdate.
- The Fedora third-party repositories prompt and the dnf5 plugin of the
  Flatpak build.
- The bundled list of web apps, and the plugin that listed the web apps
  installed with GNOME Web.
- The plugins for the parental controls, GNOME Shell extensions, drivers that
  match the hardware (`modalias`), and the repositories in
  `/etc/yum.repos.d`.
- The enrolment of a Secure Boot key for drivers built with akmods, and the
  plugin which did it for drivers built with DKMS. The store does the latter
  again, in another way (see below).
- Software Next's GitLab pipeline, with its Fedora and Flatpak builds.

What is left:

| Source | Plugin | Through |
| --- | --- | --- |
| Debian packages, from Debian and from any other apt source | `packagekit`, `dpkg` | PackageKit |
| Flatpak apps, from Flathub, FlatPark or any other remote | `flatpak` | libflatpak |
| Firmware | `fwupd` | fwupd |

With Secure Boot on, a driver which DKMS builds on the computer, such as
NVIDIA's, does not start until the firmware trusts the key DKMS signed it
with. The page of such a driver says so once it is installed: its button is
Enable, which shows a password of four digits and the steps of the firmware's
blue screen, hands the key to the firmware and restarts the computer. The key
is handed over by `gnome-software-dkms-helper`, which runs as root through
`pkexec` and takes nothing but that password. A package is such a driver when
its catalogue entry has the custom value `GnomeSoftware::requires-dkms-key`
set to `True`. The build option `dkms` leaves all of it out.

Two things were corrected for Tare on the way:

- A package is labelled as a `deb` on every system. Before, this depended on
  the system calling itself `debian` or `ubuntu`, and Tare calls itself
  `tare`.
- A local `.deb` file is recognised as bringing its own apt source when it
  ships a file in `/etc/apt/sources.list.d`.

[CHANGES-IN-THE-FORK.md](./doc/CHANGES-IN-THE-FORK.md) lists these changes and
everything inherited from Software Next.

## What comes from Software Next

Software Next gave GNOME Software a new core. App state lives in one store,
written only on the main thread, once per frame. Plugins work on their own
objects and report what they found as messages. Pages are views of the store,
so every page shows the same state and progress.
[ARCHITECTURE.md](./doc/ARCHITECTURE.md) describes the design, and
[doc/store-views.md](./doc/store-views.md) is a short guide for writing a
page against the store.

It also made the start, the categories, the details page, search and
scrolling much faster.
[Software Next's README](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next)
has the measurements. They were taken with Flatpak data in a Fedora
container; nobody has repeated them on Tare or with Debian's packages.

## What the store is meant to do

None of this is built yet.

- Install updates by itself.
- Keep the update of an app that is open until the app is closed, and
  install everything else without asking.
- Avoid restarts. Never force or schedule one, and name the smallest step
  that finishes an update: closing an app, logging out, or restarting.
- Show, for each app, every source that offers it: Flatpak remotes, added
  apt sources and Debian itself.

Tare does not curate apps. The Explore page lists the categories and the
apps released lately, and features none.

## Known problems

Seen on a Tare installation with Software Next's Flatpak build:

- Removing a package shows no progress for a long time, although the removal
  itself takes about a second.
- Package updates are held for the next restart.

## Building

On Tare or Debian testing, install what the store needs to be built, run and
tested. The list comes from the Debian packaging in this tree, and apt asks
before it installs anything:

```
make deps
```

Then build and run it:

```
meson setup --prefix $PWD/install -Dapt=true -Dpackagekit_autoremove=true build
ninja -C build install
gnome-software --quit
XDG_DATA_DIRS=install/share:$XDG_DATA_DIRS \
  LD_LIBRARY_PATH=install/lib/x86_64-linux-gnu:$LD_LIBRARY_PATH \
  ./install/bin/gnome-software
```

`make dev` does the same in one step, with a build that also has the UI trace
of the flow tests: it builds the store, tells the store that is running to
quit, empties `install/`, installs into it, and starts the new one. Emptying
it keeps out the plugins of an earlier build that the tree no longer has,
which the store would load. Either way it is
the store of your own session, with your settings, and what you install or
remove in it is installed or removed on your system.

`meson_options.txt` lists the plugins that can be turned off, such as
`-Dpackagekit=false` on a system without PackageKit.

## Testing

```
meson test -C build
```

98 flow tests in [tests/flows](./tests/flows/README.md) drive the real app
through short scenarios, such as installing an app while its details page
loads, record what every frame shows, and check it. They need a build with
`-Dui_trace=true` and the `mutter` program, which `make deps` installs. Nothing runs them automatically.

## Reporting problems

Open an [issue](https://github.com/tare-OS/tare-store/issues). Logs help:
run `journalctl --user -b -t gnome-software` after the problem happened, or
quit the app with `gnome-software --quit` and start it from a terminal with
`gnome-software --verbose`.

Report a security problem through GitHub's
[private vulnerability reporting](https://github.com/tare-OS/tare-store/security/advisories/new),
not in a public issue.

Please don't ask about this store on GNOME's Discourse, Matrix or GitLab, or
in Software Next's project.

## Use of generative AI

This store is developed with the help of generative AI, as Software Next was.
GNOME Software does not accept contributions generated by AI tools (see
[their policy](https://gitlab.gnome.org/GNOME/gnome-software#use-of-generative-ai)).
So don't take code, issues or analysis from here to GNOME Software as they
are. If something here is useful there, check it yourself and write it up in
your own words.

Contributions made with AI are welcome here.
[CONTRIBUTING.md](./CONTRIBUTING.md) says what a contribution needs, and
[AGENTS.md](./AGENTS.md) is for coding agents.

## More documentation

- [ARCHITECTURE.md](./doc/ARCHITECTURE.md): the design of the core.
- [CHANGES-IN-THE-FORK.md](./doc/CHANGES-IN-THE-FORK.md): what differs from
  GNOME Software.
- [doc/debugging.md](./doc/debugging.md): debugging the app.
- [doc/app-developers.md](./doc/app-developers.md): checking how an app
  appears in the store.
- [doc/vendor-customisation.md](./doc/vendor-customisation.md): what a
  distribution can configure.
- [doc/use-cases.md](./doc/use-cases.md): what the app is for.

## Licence and credits

GPL-2.0-or-later; see [COPYING](./COPYING).

The app is the work of the GNOME Software developers, listed in
[AUTHORS](./AUTHORS). The new core and the speed are the work of Software
Next's maintainer. Neither is involved in this store.

The [GNOME Code of Conduct](https://conduct.gnome.org/) applies here.
