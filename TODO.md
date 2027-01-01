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

## Comments in the code: fix these

- Downgrades are shown as updates. `gs_utils_compare_versions()`
  (`lib/gs-utils.c:1760`) cuts off the suffix two versions share, for
  Fedora's `.fc40`. With Debian's versions it cuts too much: `1.0-3+b1` and
  `1.0-2+b1` compare as equal, and so do `2.0-3~deb13u1` and
  `2.0-2~deb13u1`. Checked by running the function; `dpkg` orders both
  pairs. From the code, the page of an OS update then lists the downgrade
  under updates.
- A `.flatpakref` adds its source without asking.
  `_transaction_add_new_remote()`
  (`plugins/flatpak/gs-flatpak-transaction.c:812`) accepts every new
  source. The notice "Software Repository Included" needs the state
  `AVAILABLE_LOCAL`, and the app of a `.flatpakref` gets `AVAILABLE`, so it
  probably never shows. Read in the code, not seen in the store.
- `gs_download_file_async()` (`lib/gs-download-utils.c:945`) makes the
  folder and reads the old ETag synchronously. The page calls it on the main
  thread for the videos among the screenshots.
- `gs_odrs_provider_parse_success()` (`lib/gs-odrs-provider.c:592`) reads
  synchronously. When the review server answers with a 4xx error, what it
  reads is the network stream.
- An app installed from Flatpak with a new runtime shows no percentage while
  the runtime downloads, then jumps to nearly done.
  `update_progress_for_op()` puts every operation it looks at in
  `checked_ops` (`plugins/flatpak/gs-flatpak-transaction.c:261`), and
  `update_progress_for_op_recurse_up()` then takes the app for one already
  done. A table for each root operation gave the right percentages. Checked
  by running the functions on a made-up download. The loops the comment
  speaks of do end. The comments at
  `plugins/flatpak/gs-plugin-flatpak.c:1417` and `:2152` go with this one:
  the callback they want to call does nothing.
- Installing a Debian package shows no percentage
  (`plugins/packagekit/gs-plugin-packagekit.c:545`).
  `gs_packagekit_helper_cb()` finds the app by its package ID, and
  PackageKit's apt backend adds `+manual:` or `+auto:` to the ID of a
  package it installs. Checked with PackageKit 1.4.1 and a simulated
  install.
- The download of an OS update shows too low a percentage, and ends at about
  half (`plugins/packagekit/gs-plugin-packagekit.c:5296`). The helper gives
  the overall percentage only to the package reported last, and
  `lib/gs-store-runner.c` shows the average of all of them. Checked by
  running the helper on 100 made-up packages.
- With several firmware updates at once, progress and errors can show on the
  wrong device (`plugins/fwupd/gs-plugin-fwupd.c:1404`). fwupd installs one
  at a time, but the plugin starts them all, and each start replaces
  `app_current`. `fwupd_device_get_percentage()`, since fwupd 1.8.11, tells
  them apart; `meson.build` asks for 1.6.2. Read in the code.

## Found while checking the comments

No comment in the code marks these.

- The Updates page redraws at 60 frames a second while it is open, even with
  nothing to do. Its loading spinner names the whole page as its widget
  (`src/gs-updates-page.ui`, `AdwSpinnerPaintable`), so it is never hidden.
  The details page names its status page. Measured: 0 frames without the
  spinner.
- After an update is started and cancelled, the app's row on the hidden
  Installed page keeps the window redrawing at 60 frames a second. Measured;
  the cause is not certain. `gs_progress_button_set_show_progress()` takes
  the CSS class away, but the animation may stay.
- Cancelling a queued app from its row. On the search page,
  `gs_search_page_app_row_clicked_cb()` has no case for a queued app, so
  the button probably does nothing. On the Installed page the row calls
  `gs_page_remove_app()`, which probably asks to uninstall the app. Read in
  the code.
- `gs_dbus_helper_query_search_file_cb()` (`src/gs-dbus-helper.c`) never
  frees its task, so each SearchFile call leaks it and a reference to the
  helper. Read in the code.

## Comments in the code: code that can probably go

- `src/gs-updates-page.ui:91` and `src/style.css:522`: `AdwStatusPage` can
  show the image, for about 75 changed lines in the `.ui`, the `.css` and
  the `.c`. It needs `paintable`, as the icon name draws the tick thinner,
  and a CSS rule for the size, which is 128 px otherwise. The description is
  no longer dimmed. Not compared at scale 2.
- `src/gs-age-rating-context-dialog.c:124`: AppStream has the titles, the
  groups and the descriptions for unknown values since 1.2.2, but not the
  icons. `meson.build` asks for 0.16.4. All 27 entries were compared: only
  the group of `language-discrimination` differs.

## Comments in the code: only the comment is outdated

The code is right in all of these. Remove the comment or reword it.

- Progress reporting: `plugins/flatpak/gs-plugin-flatpak.c:1774` and
  `plugins/packagekit/gs-plugin-packagekit.c:1188`. The uninstall job does
  nothing in the callback these want to call.
- Already handled:
  - `plugins/flatpak/gs-flatpak-transaction.c:749`: the end of life is
    shown in the app's row, its context bar and its safety dialog.
  - `lib/gs-category.c:383`: the parent is needed, by the size, the
    translations and the queries of a category.
- Wrong reference or wording:
  - `src/gs-updates-section.c:448`: the workaround is needed. GTK fixed only
    `GtkSpinner` (gtk#1025); with GTK 4.24.1 the hidden button's CSS
    animation still redraws at 60 frames a second without it. The flow tests
    f39, f40 and f44 need it too.
  - `src/gs-safety-context-dialog.c:164`: the comment it means is the one
    about unknown permissions in `gs-app-context-bar.c`.
  - `src/style.css:376` and `src/style.css:387`: they speak of libhandy, and
    the second of a port to GTK 4 that is done. The styles are in use.
  - `meson.build:93`: the issue was closed as a duplicate of meson#13024,
    which is open.
- Questions or notes, not tasks:
  - `plugins/flatpak/gs-flatpak-transaction.c:190`: no operations means
    that all were skipped, which is not an error.
  - `plugins/flatpak/gs-flatpak-transaction.c:532`: 500 ms is a choice, as
    each report is a commit of the store.
  - `plugins/flatpak/gs-flatpak-transaction.c:734`: the first remote is the
    right one, as libflatpak sorts them by priority.
  - `lib/gs-plugin-job-refine.c:143`, `:358` and `:503`
  - `src/gs-age-rating-context-dialog.c:859`: AppStream only has the long
    form.
  - `lib/gs-plugin-job-list-apps.c:456`
  - `lib/gs-app-query.h:57`: it is a Plasma service, which apps ask for over
    D-Bus as the resource type `plasma-service`.
  - `src/gs-dbus-helper.c:189`: the interface names no error for this.
  - `src/gs-app-details-page.c:253`: no caller passes NULL. The setter's
    documentation is wrong to allow it.
  - `plugins/flatpak/tests/flatpak.c:1674`, an assertion commented out: the
    test's repository is too small for more than about 6 reports. It can go,
    with `progress_cnt`.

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
- Not verified: `src/gs-description-box.c:98`. The GTK merge request it
  names (gtk!3949) could not be loaded.

## Comments in the code: future work

- Speed:
  - Plugins refine apps one after the other, because some need what another
    found (`lib/gs-plugin-job-refine.c:45` and `:325`). A large change.
  - A Flatpak search asks libflatpak, one by one, whether the apps with a
    silo of their own are still installed
    (`plugins/flatpak/gs-flatpak.c:5252` and `:5329`). The list of
    installed refs the plugin keeps could answer. Nothing was measured.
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
