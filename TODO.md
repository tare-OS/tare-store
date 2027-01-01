# To do

What is left open by the memory-safety audit of December 2026 and the fixes
after it, and by a review on 1 January 2027 of every `FIXME` and `TODO` in
the code. Each entry says what is wrong, where, and what was checked. Line
numbers are those of `5935e2505`. Remove an entry with the commit that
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

## Comments in the code: code that can probably go

- `plugins/packagekit/packagekit-common.c:66`: the `#else` is for
  PackageKit before 1.2.4, and the build needs 1.2.5.
- `src/gs-common.c:220`: `already_enabled` is always false, so the branches
  for it never run.
- `src/gs-details-page.c:2837`: a queued install is already cancelled
  through its job a few lines above, so this looks unreachable.
- `src/style.css:194` and `src/style.css:687`: GTK fixed the background of
  the tile in October 2021 (gtk#4324). Look at the tile without the padding.
- `src/gs-updates-section.c:448`: the GTK issue (gtk#1025) was closed in
  June 2024, but how was not seen. Test without the workaround first.
- `src/gs-updates-page.ui:91` and `src/style.css:522`: larger images in a
  status page were asked for in libhandy#448, closed in August 2021. Try
  `AdwStatusPage` with the 300 px image.
- `meson.build:245`: Meson's `gnome.post_install()` can take the place of
  `build-aux/meson_post_install.sh`.

## Comments in the code: only the comment is outdated

The code is right in all of these. Remove the comment or reword it.

- Progress reporting. The install, update and uninstall jobs do nothing in
  the callback these want to call:
  - `plugins/flatpak/gs-plugin-flatpak.c:1417`, `:1774` and `:2152`
  - `plugins/packagekit/gs-plugin-packagekit.c:545`, `:1188` and `:5296`
- Already handled:
  - `plugins/flatpak/gs-flatpak-transaction.c:261`: loops are detected.
  - `plugins/flatpak/gs-flatpak-transaction.c:749`: the end of life is
    shown in the app's row, its context bar and its safety dialog.
  - `lib/gs-category.c:383`: the parent is needed, by the size, the
    translations and the queries of a category.
  - `plugins/fwupd/gs-plugin-fwupd.c:1404`: fwupd's maintainer says it
    installs one update at a time (fwupd#5522).
- Wrong reference or wording:
  - `src/gs-safety-context-dialog.c:164`: the comment it points to is gone
    from `gs-app-context-bar.c`.
  - `src/style.css:376` and `src/style.css:387`: they speak of libhandy, and
    the second of a port to GTK 4 that is done. The styles are in use.
  - `meson.build:93`: the issue was closed as a duplicate of meson#13024,
    which is open.
- Questions or notes, not tasks:
  - `plugins/flatpak/gs-flatpak-transaction.c:190`, `:532` and `:734`
  - `lib/gs-plugin-job-refine.c:143`, `:358` and `:503`
  - `src/gs-age-rating-context-dialog.c:124` and `:859`
  - `lib/gs-plugin-job-list-apps.c:456`
  - `lib/gs-app-query.h:57`
  - `src/gs-dbus-helper.c:189`
  - `src/gs-app-details-page.c:253`
  - `plugins/flatpak/tests/flatpak.c:1674`, an assertion commented out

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
