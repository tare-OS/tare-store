# Changes in the fork

Tare Store is a fork of Software Next, which is a fork of GNOME Software.
This document lists first what Tare changed in Software Next, then what
Software Next had changed in GNOME Software.

# Changed for Tare

Since the split from Software Next's `next` branch at `c00c21e5c`, on
2026-12-26. Every commit explains what it does and why:
`git log c00c21e5c..main`.

## Name

- Called **Tare Store** in the launcher, the window title, the About dialog,
  the metainfo and the background service. Links point to this project.
- The Debian packaging names this project and its maintainer. It makes one
  package, `tare-store`, which replaces the five of Debian's GNOME Software
  and provides their names.
- Sentences in the app, its settings schema and its help pages that named
  the app say Tare Store. The translation files have the new English text,
  so their translations still apply, with the old name in them. The European
  Portuguese one says Tare Store, and has the sentences the fork added.
- The app ID stays `org.gnome.Software` and the program `gnome-software`.
- Versions start again at 1.0.0. The Debian package carries an epoch, so the
  `gnome-software` it provides is newer than Debian's. An app that names the
  least GNOME Software it works with is still held against 51.1, the version
  the store comes from.

## Only Debian and Tare

- Removed the plugins for other distributions and package formats:
  rpm-ostree, Fedora's language packs, Fedora's release list
  (`fedora-pkgdb-collections`), Endless's updater (`eos-updater`), openSUSE's
  release list, Snap and systemd-sysupdate, with their build options, tests
  and packaging.
- Removed the search for a language pack at each check for updates, which
  only the plugin for Fedora's language packs answered.
- Removed what was left of Snap in the store: its row in the list of an
  app's sources, its icon and name as a packaging format, and the check
  that kept a snap's launcher from opening for a Debian package.
- Removed the Fedora third-party repositories helper, with its prompt on the
  overview and its section in the Software Repositories dialog. Apt sources
  are listed and switched through PackageKit, as before.
- Removed the bundled list of web apps, its submodule and its build options,
  and the plugin that listed, installed and removed web apps through GNOME
  Web. Tare ships Firefox, and GNOME Web manages its own web apps.
- Removed web apps from the pages too: their sections of the Installed page
  and of a category page, and the note that one needs an internet
  connection. The store leaves the web apps of a catalogue out: in Debian's
  that is Cockpit, which apt still installs and the store still updates as a
  package.
- Removed the parental controls: the plugin that read those of the user's
  account, and what hid an app, or its Open button, by them. The store shows
  every account the same apps, with their age ratings. Flatpak's own check
  of the parental controls, when it installs an app, is Flatpak's and stays.
- Removed the mark on the tile of a driver that matches the computer's
  hardware. Only the plugin that compared drivers with the hardware set it,
  and that plugin was already gone, so no tile showed it.
- Removed the recipes that built the store as a Flatpak, with the fuse
  patches and the fusermount relay they needed. Tare installs the store as
  a Debian package.
- Removed Software Next's GitLab pipeline and issue template, and its
  documents about following GNOME Software's releases.
- Removed the distribution upgrade banner of the Updates page, with the
  dialog listing what an upgrade removes, the notification of a finished
  upgrade, and the plugin interface and store jobs behind them. No plugin
  left in the store lists a distribution upgrade.
- Removed the translations of the help pages, which were partly out of
  date. The help is in English.
- Removed GNOME Software's release history and its screenshots from the
  metainfo, which describes Tare Store and lists no release yet.
- Removed GNOME Software's project description file,
  `gnome-software.doap`. Its maintainers are listed in AUTHORS.
- Removed the “Editor’s Choice” section of the Explore page, with the
  `is-curated` query behind it and what the plugins did to answer it. Tare
  does not curate apps and nothing marks one as `GnomeSoftware::popular`, so
  the section was always empty and each load of the page ran its query.
- Removed the featured apps: the carousel of the Explore page and its
  section of deployment-featured apps, the carousel and the “Editor’s
  Choice” section of a category page, the `Featured` subcategories, the
  `is-featured` and `deployment-featured` queries and what the plugins did
  to answer them, the `featured` and `deployment-featured` commands of
  `gnome-software-cmd`, the feature tile with its CSS parser and the step
  of every refine job which downloaded the pictures its CSS named. Tare
  ships no list of featured apps and Flathub's data marks none, so the
  sections were empty on Tare, while each category loaded a second result
  set for them.
- Removed the key colors of an app, which only the feature tile drew with:
  the colors taken from its icon, the `GnomeSoftware::key-colors` value and
  the `<branding>` colors of its metainfo, which are no longer read.
- Icons are downloaded at 128 px at most, the size of the details page's,
  instead of the feature tile's 160 px.
- Removed the points of an app (its “kudos”), such as for a recent release or
  a large icon: nothing was sorted by them any more, but each opening of a
  details page worked them out. Whether the app is translated into the
  user's language, which the details page says, is kept on its own. The
  refine flag `kudos` of `gnome-software-cmd` is now `translations`.

## Debian packages

- A package from PackageKit is always labelled as a `deb`. Before, the label
  depended on the system's ID being `debian` or `ubuntu`, so Tare, whose ID
  is `tare`, got none.
- A local package is taken to bring its own source when it ships a `.list`
  or `.sources` file in `/etc/apt/sources.list.d`, instead of a `.repo` file
  in `/etc/yum.repos.d`.
- A package from Debian's archive is named as Debian's: its source reads
  "Debian", and its safety tile "Reviewed by Debian". Before, every official
  package took the name of the distribution, so on Tare, which is made from
  Debian, Debian's packages read "Tare". The distribution's name is kept for
  the official packages it makes itself.
- On Tare, the packages of Tare's own archive are official, as Debian's are.
  Before, they counted as provided by a third party.
- An installed package is official when its repository is. PackageKit says
  of an installed deb how it came to be installed, `manual:` or `auto:`,
  before its origin, where the store expected `installed:`, so a package
  with no catalogue entry matched none of the official repositories.
- A package is official only when its source is signed by a key of the
  official repositories: on Tare, Debian's archive key or Tare's. A source
  writes its own origin, so any source could write "Debian" and have its
  packages read "Reviewed by Debian". The store checks the `Release` file of
  each apt source against the keyrings in the setting
  `official-repos-keyrings`, with `sqv` as apt does, in a thread, when a
  details page first asks. An origin which an unsigned source gives too is
  official for neither. With no keyring set, the origin decides, as before.
- A Flatpak remote is never official, and neither are its apps. A remote has
  the name it was added with, such as that of a `.flatpakrepo` file, so the
  apps of one named `debian-apps` read "Debian", and a system remote of that
  name had no Remove button in Software Repositories.
- A `.deb` opened from a file is never official. One with the name of an
  installed Debian package was shown as Debian's, whoever made it, because
  its app also had the ID of the installed package. Its details page now
  names the source "Local file", as for any other file.
- An installed package from elsewhere is not official when Debian has an
  update with its name. PackageKit gives no origin for an installed package
  which has an update, so the origin of the update decided for both. The
  store now asks apt, with `apt-cache show` in a thread, who maintains the
  two, and the package is official only if it is the same. This runs when a
  details page opens, for an app with an update alone. `apt-cache show` of
  two packages took 20 ms, and 57 ms where dpkg had changed its database
  since apt last wrote its cache (mean of 5 runs, Debian forky, Ryzen 7
  5700U).

## Sources of an app

- The Debian package and the Flatpak of VS Code, Claude and Firefox are one
  app with several sources. Their IDs differ, and nothing in their metadata
  says that they are the same, so the store listed such an app twice, and
  neither page offered the other source. The store installs a catalogue
  file, `data/catalog/tare-store-same-apps.xml`, which links the two IDs.
- A package's source says which host it comes from, `deb.debian.org` or
  `packages.microsoft.com`, as a Flatpak remote does. The store reads it
  from the `Release` files apt keeps of its sources, in a thread. Before,
  nothing named the host of a package's source, and every package's row in
  the list of an app's sources read "Unknown source".
- A source whose host is not known, or whose host is already its name, has
  no second line in that list. "Unknown source" read as a warning about a
  source the person added themselves.
- A package from another source than Debian's or the distribution's is
  named after who makes the app, when its catalogue says so: "Anthropic"
  over `downloads.claude.ai`. Before, it was named by its origin, an ID such
  as `code_stable-stable-main` or the host again. A package of Debian's is
  never named so: Debian makes packages of the apps of others.
- Where such a name stands alone, as in the safety dialog, the host of the
  source follows it: "Anthropic • downloads.claude.ai". The source chose the
  name, and could have chosen "Debian". The origin button is too narrow for
  both: it shows the name, and the host of any source in its tooltip.
- An installed package which is in no source, and has no update by the same
  maintainer in one, is from "Unknown source", with no host. It had the name
  and the host of the catalogue with an app of that name, so a Calculator
  from elsewhere read "debian-forky-main • deb.debian.org". This is so for
  one installed from a file too, once it is installed.
- A `.flatpakref` file brings sources: the one of its app, and the one of the
  runtime. The store added them with the app and did not say so. It asks
  before the install starts, and shows the address of each source which is
  not set up yet, as a file can call its source "flathub".
- The safety dialog shows the name of a source, a licence and a package
  name as they are written. It took them for markup, so a name with "&" left
  its row empty, and one with tags could show a link there.

## Progress

- Installing a Debian package shows its percentage, and its Cancel goes
  insensitive once the install can no longer be cancelled. Before, the row
  showed no percentage from start to end. PackageKit's apt backend names a
  package it installs with `+manual:` or `+auto:` before its origin, and the
  store looked for the app by the ID a query had given.
- The bar of an install moves through the download in its first half and
  through dpkg in its second. PackageKit reports the two one after the
  other, each from 0, and the store lets no percentage fall: the bar would
  stay at the end of the download while dpkg ran. A removal, a package
  already downloaded and the download of an OS update have the whole bar.
- The download of an OS update shows the percentage of the whole download.
  Before, it ended at about half: PackageKit's percentage is that of the
  transaction, the store gave it only to the package named last, and the
  row shows the average over the packages. An app installed with the
  packages it needs has the percentage for the whole install too.
- A Flatpak app installed or updated with a new runtime shows a percentage
  while the runtime and its locale download. Before, it showed none and
  then jumped to nearly done.
- Cancel goes insensitive for every app of an install at once, those which
  come with it included, and only for its own transaction. Before, it stayed
  sensitive on an app until PackageKit named its own package.
- Packages and local `.deb` files installed in one job each have their own
  progress. Before, the apps of one transaction showed the progress of the
  other too.
- With several firmware updates at once, the progress and the errors are
  those of the device being updated. fwupd works on one at a time and says
  which since 1.8.11, which the build now needs. A download of firmware no
  longer moves the bar of an install.

## Speed

- A download to a file makes its folder, and reads and writes its ETag, in
  a thread. These waited for the disk on the main thread, for the videos
  among the screenshots of a details page, the ratings file and a
  `flatpak+https` link.
- A cached screenshot which the server says is still current is marked as
  such on the disk in a thread. This waited for the disk on the main thread.
- The answer to a failed fetch of reviews is read without blocking. Its
  body was read on the main thread as soon as the headers came, so the
  details page froze until the review server had sent it. With a local
  server that sends the body 1.0 s after the headers, the longest frame
  after the details page of a test app opened was 1009, 1008 and 1064 ms
  before and 90, 96 and 101 ms after (three runs each, headless, a build
  with `-Dui_trace=true`).
- The reviews and the ratings are looked for, read and written on the disk
  in threads, and so are the folder of a `flatpak+https` link and the
  screenshots of a details page. Without a network, the page leaves out the
  screenshots which are not on the disk, so it waits for the thread which
  looks for them before it shows the app, and its text does not move. That
  can show the app one frame later than looking on the main thread did.
- The picture of the Updates page when there is nothing to update is a PNG.
  As an SVG with gradients it made GTK compile shaders the first time it was
  drawn with an empty shader cache: after updating all the apps (flow F7,
  headless, each run with an empty cache, a build with `-Dui_trace=true`),
  the frame which brings the picture took 455, 476 and 511 ms before, and
  under 50 ms after, in three runs each.
- The icons of the categories Create, Develop and Socialize have linear
  gradients in place of radial ones, and look almost the same. GTK compiled
  shaders for the radial ones the first time it drew them with an empty
  shader cache. When the store opens on the Explore page with the tiles of
  all six categories and 12 new apps (a flow file of its own, headless, a
  build with `-Dui_trace=true`, old and new in turn), the frame which brings
  them took 971 to 1785 ms before, with a median of 977 ms, and 425 to 471 ms
  after, with a median of 429 ms, in seven runs each with an empty cache and
  GTK's Vulkan renderer on an AMD Lucienne GPU. With a warm cache (54 to
  63 ms), or with the OpenGL renderer and an empty one (367 to 430 ms),
  there is hardly a difference. `make check` fails when an icon has a radial
  gradient.
- A report of progress for one package of an OS update costs the same for
  any number of packages. Before, each one added up all of them.
- The idle store rests. It woke up 60 times a second, painting nothing, for
  as long as the Updates page was open, and after an update was cancelled
  or finished or an add-on installed, for as long as the row existed: an
  animation which was no longer shown went on. Counted as ticks of the
  frame clock, headless, with GTK 4.24.1: 60 a second before and none
  after, in two runs of each case.

## Fixes

- The page of an OS update lists a downgrade of a Debian package under
  Downgrades. The comparison of versions cut off the suffix two versions
  share, for Fedora's `.fc40`, and so took `1.0-3+b1` and `1.0-2+b1` for
  equal. AppStream's comparison is used as it is: it gave apt's order for
  92,818 pairs of versions from the package lists of a real system, where
  the old code got 18 wrong.
- Cancel on the row of an app which waits for the network takes it out of
  the queue. On the Installed page it asked whether to uninstall the app,
  and on the page of the apps which open a file format it did nothing; the
  app was installed once the network came back.
- A search for the package of a file over D-Bus no longer leaks memory at
  each call.
- When fwupd needs something from the user before it can update a device,
  the store says "Firmware update could not be applied" with what fwupd
  asks for. Before, a failed install showed fwupd's sentence alone, and a
  failed unlock of a locked device showed nothing.
- A firmware update whose download fails, or whose device cannot be
  unlocked, shows a notification with the reason. Before, it ended without a
  word and the row offered the update again. Cancelling it shows nothing.
- An update which fails says "Unable to update" and why, such as a low
  battery or a missing charger. Before, the Update button and Update All said
  "Unable to download updates" for most failures, also when the download was
  fine.
- Each operation which fails gets its own notification. Before, a failure
  could show the notification of an earlier one again, or nothing at all
  after an update had failed to download in the background.
- A `.flatpakref` which doesn't say where its runtime is opens if the runtime
  is installed or in a source which is set up, as with `flatpak install`.
  Before, the store said that it couldn't find the app.
- The store exits while Flatpak asks for the password to add a source, as
  for a `.flatpakref`, and the question goes away with it. Before, it exited
  only once the question was answered.
- A check for new firmware during a firmware update no longer changes the
  percentage of the update: it jumped to 100% when the check had downloaded
  something.
- Enabling a firmware source downloads its data at once. Before, its updates
  showed up after the next check.
- Search results keep their order. Before, an app moved up once its details
  page had been opened, and in the search of GNOME Shell it came before all
  the others.
- Several parts of the store can ask for the same new cache folder at once.
  The ones which came second failed, as the folder was there already.

## Icons

- An app is drawn with the icon the icon theme has for it, found by the
  icon name its catalogue entry gives or else by its ID, when the theme has
  it large enough for the place. The catalogue's picture is used otherwise.
  Before, the picture came first, so the store showed another icon than the
  rest of the desktop, and never one of Tare's own drawings.
- The icon of an app opened from a `.flatpakref` stays. It was read from a
  temporary folder when the page drew it, and the store empties that folder
  when it opens the file again to look for other sources of the app. Then the
  page showed no icon, or the generic one.

## Translations

- Taken from GNOME Software, as of 2026-12-28: a new Azerbaijani
  translation, and newer Valencian, Czech, Indonesian, Georgian, Latvian,
  Polish, Brazilian Portuguese, Romanian and Slovak ones, for the sentences
  the store still has.

## Tests and documents

- The test data is Debian's: the `os-release` file and the second source
  of flow F34.
- The documents are written for Tare.
- Each flow test has a system bus of its own. Before, one which installs a
  Flatpak app asked for a password, and then added its test sources to the
  system.
- Each flow test has a runtime folder of its own (`XDG_RUNTIME_DIR`). Before,
  a session which ended removed the accessibility socket of the others, and
  flows which ran at the same time failed.
- `make deps` installs what building, running and testing the store needs.
- Removed Software Next's audit of itself, `FORK-AUDIT.md`.

# Inherited from Software Next

What Software Next changed compared with GNOME Software, as of 2026-11-19
(its `next` compared with its `main`, about 700 commits since 2026-09-24).
Issue numbers link to Software Next's tracker; the ones labelled
[upstream-main](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/?label_name%5B%5D=upstream-main)
are bugs that GNOME Software has too. What it changed for other
distributions, and how it published its builds, is left out, as that is no
longer here.

## Name and project

- Called **Software** on the desktop, like the Software it replaces, and
  **Software Next** in its About dialog and on FlatPark; its own icon is a
  light, rounded bag. The app ID stays `org.gnome.Software`, because the
  desktop opens that ID for app details and search ([#72](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/72)).
- The metainfo says what Software Next does better and that it is unofficial
  and AI-assisted.
- Marked as an unofficial, experimental build; links point to Software Next's
  project and issue tracker, not to GNOME.

## A new core

- App state lives in one store, written only on the main thread, once per
  frame ([ARCHITECTURE.md](./ARCHITECTURE.md)).
- Plugins still work on their own `GsApp` objects; at the end of each job,
  what they found goes to the store as a message.
- Pages are views of the store: lists follow it by keyed diffs and keep
  their rows instead of reloading.
- Installs, updates, removals and update downloads are jobs
  of the store, so every page shows the same state and progress of an app.
- The page reload, the loader's 5 s reload delay, the install queue and
  `GsJobManager` are gone; pages watch the queries they show.
- `GsApp` no longer notifies widgets; widgets follow a store handle per app.
- Queued installs are held back on a metered network.
- Unused API, GObject properties and write-only fields were removed.
- The heap is trimmed once the store is idle, and caches are dropped while
  the window is hidden.

## Speed

Measured on one laptop, median of ten runs, upstream main of 2026-09-29
compared with Software Next (full table in [its README](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next)):

- Start until the overview shows its apps: 3.11 s → 0.63 s.
- Open Games right after the start, icons shown: 3.29 s → 0.32 s.
- Details page of Firefox ready: 2.54 s → 0.01 s.
- Search for "text", results shown: 27.9 s → 0.15 s.
- Longest frame while a category opens: 208–770 ms → 28–53 ms.

What made the difference:

- Search, overview and category pages refine only the apps they show, and
  only the fields they show (no permissions for search results).
- No blurred icon shadow redrawn for every tile on every frame ([#12](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/12)).
- Details pages show at once and fill in slow data (sizes, permissions)
  later.
- Category pages use a grid view that only creates the tiles around the
  shown ones, keep their apps once loaded, and ask only for the icons on
  screen.
- The Flathub summary is no longer validated for each lookup ([#13](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/13)).
- Background work (update checks, metadata refresh, silo rebuilds) runs in
  its own worker lane and no longer blocks pages.
- ODRS ratings are parsed in a thread and kept parsed; the TLS database
  loads in a thread on the first download.
- AppStream silos are cached and indexed per category and per ID; the
  Flatpak plugin keeps remote and installed refs in hash tables.
- Screenshots load in a thread and only the ones next to the shown one are
  decoded; icons and screenshots honour 304 responses.

## User interface

- Screenshots open full screen in a viewer, with zoom at the pointer,
  captions, previous/next, and closing back into the page. A swipe up or
  down closes it, the screenshot following the fingers as the system's
  natural scrolling setting says ([#84](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/84)).
- Swipes move one leaflet at a time and land where they came from.
- Lists update in place; rows that leave slide out instead of the list
  reloading.
- The details page keeps its buttons and progress across state lookups,
  shows the source an app is in use from, and shows the icon when it
  arrives.
- Category pages scroll back up when a category is opened again.
- Carousels stay still while a page slides over them.

## Updates and the background service

- Updates load in the background when the page isn't shown, and after a
  check on any page.
- Update notifications come once a day, also across restarts ([#78](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/78)).
- In manual mode only critical updates are notified.
- A reconnect runs the daily update check once, so an automatically
  updated app is notified about once, not once per network change.
- With downloads off, no "could not check for updates" message and no
  reminder of known updates.
- Offline updates prepared by PackageKit can be cancelled from the Flatpak.
- The Installed Updates list shows only firmware recorded in this boot
  ([#68](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/68)).

## Backends and plugins

- **Flatpak:** fewer metadata downloads after installs, silo rebuilds in the
  background, refresh failures reported only by the refresh job, broken
  remotes without a summary no longer break other operations, launches of
  system and user Flatpak apps from inside the sandbox, the system
  installations refreshed from the sandbox too ([#86](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/86)).
- **PackageKit:** works from the Flatpak sandbox, removes dependencies an app
  no longer needs, reads apt's catalogs.
- **fwupd:** lists only this boot's results as installed.
- Uses the host's GSettings overrides and Vendor.conf in the Flatpak.

## Fixes for upstream bugs

Each has an issue with the fix, for example:

- Remove button comes back after uninstalling a Flatpak app ([#1](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/1)).
- Details page jumps to the top after installing ([#2](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/2)).
- Queued installs installed twice when the network comes back ([#8](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/8)).
- Installs of the same priority run in reverse order ([#7](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/7)).
- Screenshot requests send a localized If-Modified-Since, so servers never
  answer 304 ([#19](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/19)).
- Icons downloaded one at a time ([#24](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/24)).
- System bus connection unreffed once too often ([#57](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/57)).
- An installed app opened from a link shows up as another source with
  Install, such as the Firefox snap as the Flathub Firefox ([#82](https://gitlab.gnome.org/user_c1a5830a/gnome-software-next/-/issues/82)).
- 61 such issues in all.

## The Flatpak build

The recipes are gone (see above); the code is still in the tree.

- Built as a Flatpak, it can run in the background in place of the system's
  Software (user unit, autostart before GNOME 49) and gives the system's
  Software back after a failure or when it is removed.

## Testing

- A UI trace and flow runner: 65 flow tests drive the real app through
  scenarios and check what every frame shows.
- A dummy catalogue plugin that can behave like Flatpak and like plain
  system packages, for the flows.
