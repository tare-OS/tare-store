# To do

What is left open by the memory-safety audit of December 2026 and the fixes
after it, and by a review on 1 January 2027 of every `FIXME` and `TODO` in
the code. Each entry says what is wrong, where, and what was checked. Line
numbers are those of `ecd9eb325`. Remove an entry with the commit that
closes it, and the comment in the code with it.

## Limits of the signature check

These follow from how the check works. Each is a decision to take, not a
defect to patch.

- An installed package whose version is in no index any more has the
  origin `local` in PackageKit. When an official source has an update for
  it, it is official if both have the same maintainer. So a package of
  Debian's that someone built again under the same maintainer is shown as
  Debian's, and one whose maintainer Debian changed is shown as a third
  party's until it is updated. In December 2026 Debian changed that of 149
  of the 14,611 packages it updated in forky.
- An installed package that no official source offers any more has nothing
  to be compared with. It is shown as a third party's, even if it came from
  Debian.
- The signed sources are read again when apt's lists change or the setting
  does. A keyring that changes on disk without either is noticed at the
  next start.
- The check reads the `Release` files as apt does and names sources as
  PackageKit's apt backend does. A change in either can make the check
  wrong. The unit tests in `plugins/packagekit/tests/packagekit.c` hold
  what both do today; nothing compares them with apt or PackageKit
  themselves.

## Found while checking the comments

No comment in the code marks these.

- A `.flatpakref` without `RuntimeRepo` does not open when its runtime comes
  from another source, even if that runtime is installed. The details page
  shows its error page, and the log says "requires the runtime … which was
  not found"; `flatpak install --from` installs the same file.
  `gs_flatpak_file_to_app_ref()` (`plugins/flatpak/gs-flatpak.c`) resolves
  the file in a temporary installation, which has no other source and no
  runtime. It opens if the source of the app has the runtime too and the
  file has `SuggestRemoteName`. Tested with Flatpak 1.18.6.

## Found while fixing

No comment in the code marks these either. They were found on 1 and 2
January 2027 while the entries above were fixed, at `03b2a1477`.

The main thread:

- Without a network, the details page still looks for its screenshots on the
  disk on the main thread (`gs_screenshot_image_load_now()`), as it leaves
  out those which are not there. From a thread it would be drawn without
  them first, and its text would then move down.
- `gs_screenshot_image_complete_cb()` (`src/gs-screenshot-image.c`) touches
  the cached file on the main thread when the server answers that it did not
  change. Read in the code.

Firmware:

- A check for new firmware uses the client the installs use, whose
  percentage is that of its downloads too. During an install, the app being
  updated can show the percentage of the check. Read in the code.

Other:

- An update which fails is titled "Unable to download updates", whatever
  failed. `gs_shell_show_event()` (`src/gs-shell.c`) takes each update job
  without the flag `NO_DOWNLOAD` for a download, and the Update button and
  Update All start jobs which download and install. So the titles of
  `gs_shell_show_event_update()`, such as "Unable to update: low battery",
  are not shown for them either. It should look for `NO_APPLY` instead. Seen
  in a flow whose update fails, with the dummy catalogue.
- The store does not exit while a call to Flatpak's system helper waits for
  a password. Seen in a run of flow F81.
- The Create, Develop and Socialize icons of the Explore page have radial
  gradients, as the picture of the Updates page had. With a cold shader
  cache, drawing them took 0.5 to 0.8 s in a test program. Not measured in
  the store.

Tests:

- No flow test loads the PackageKit plugin, and none reaches a download or
  the review server: the runner has no HTTP server, `tests/flows/run.sh`
  sets `review-server` to nothing, and the dummy catalogue has no videos.
  The fixes of the progress of PackageKit and of the two blocking calls have
  unit tests only.
- No test sees the percentage of a real Flatpak download. The test
  repositories are about 2 kB, and all 36 reports of the `flatpak` unit test
  are estimates without a size. It would take a large repository behind a
  slow server.
- No flow test can see whether the idle store rests: with the trace the
  frame clock always runs. The two fixes of that kind were measured with a
  counter of frame clock ticks loaded into the store.
- Five unit tests (core, dpkg, dummy, flatpak and fwupd) open the real
  session bus and the real system bus: `GsPluginLoader` needs both, and its
  setup fails without a session bus. A private bus as the wrapper of the
  test setup would keep them off the session's, but `meson test --gdb` and
  `--wrapper` refuse a setup which has a wrapper. Seen with a log of every
  `connect()` of the tests.
- No flow test sees an install for the whole system, which is the store's
  default: on a flow's own system bus there is no Flatpak system helper, and
  the plugin installs for the user instead. A stub of the helper on that bus
  would show the calls the store makes.
- Flows which run at the same time disturb each other. With
  `run.sh --headless`, some stores log "Unable to connect to the
  accessibility bus" and so fail I4: 21 of 90 runs, three at a time. The
  sessions share `XDG_RUNTIME_DIR`, and probably one which ends removes the
  socket of another; a folder for each flow was not tried. Each session also
  takes several of the 128 inotify instances a user has, and with none left
  the store does not start. Run one suite at a time.

## Comments in the code: keep

Nothing to do until what each one waits for changes.

- The issue it names is still open:
  - `src/gs-app-details-page.c:412` (libadwaita#718)
  - `src/gs-shell.ui:227` (gtk#3134)
  - `lib/gs-icon.c:294`, `lib/gs-remote-icon.h:22` and
    `lib/gs-remote-icon.c:45` (glib#2345)
  - `plugins/packagekit/gs-plugin-packagekit.c:5362` (PackageKit#605)
- A workaround or a limit still in use:
  - `lib/gs-silo-wrapper.c:119` and `:130`, and
    `plugins/flatpak/gs-flatpak.c:3736` and `:3803`: the issue they name is
    closed, but whether the code works without them was not tested.
  - `lib/gs-icon.c:210`: appstream-glib was fixed in March 2021, but a
    Flatpak source may still have data made before that.
  - `plugins/packagekit/gs-packagekit-helper.c:51`
- `src/gs-age-rating-context-dialog.c:124`: AppStream has the titles, the
  groups and the descriptions for unknown values since 1.2.2, but few of the
  translations. The store has them in 60 languages and AppStream 1.2.4 in
  14, without German, Spanish, French or Italian. Look again when AppStream
  has caught up. It does not have the icons.
- Not verified: `src/gs-description-box.c:98`. The GTK merge request it
  names (gtk!3949) could not be loaded.

## Comments in the code: future work

- Speed:
  - Plugins refine apps one after the other, because some need what another
    found (`lib/gs-plugin-job-refine.c:45` and `:325`). A large change.
- What users see:
  - Updates with no desktop app among them, such as runtimes alone, give no
    notification (`src/gs-update-monitor.c:392`).
  - The storage dialog leaves out add-ons
    (`src/gs-storage-context-dialog.c:192`).
  - An app gets the points for having screenshots, which count in the order
    of search results, only if its screenshots were asked for
    (`lib/gs-appstream.c:1671`).
- Structure:
  - `gs_utils_ask_user_accepts()` waits for the answer in a nested main loop
    (`src/gs-common.c:664`).
  - The D-Bus objects are exported while the helper is constructed, where a
    failure can't be reported (`src/gs-dbus-helper.c:877`).
  - The dummy plugin sleeps during an update
    (`plugins/dummy/gs-plugin-dummy.c:1280`).
