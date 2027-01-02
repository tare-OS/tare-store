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

- `gs_search_page_app_row_clicked_cb()` (`src/gs-search-page.c`) and its
  `button-clicked` connection can never run: the rows of the search page
  show no button. Seen in the trace of a flow test.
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

- `gs_screenshot_image_load_async()` (`src/gs-screenshot-image.c`) asks the
  disk on the main thread, each time a screenshot is loaded: `g_file_test()`
  three times, `gs_utils_get_cache_filename()` twice, once making the
  folder, `gs_utils_get_file_age()`, and `g_file_query_info()` in the
  function it calls for a file which is there. Read in the code.
- `lib/gs-odrs-provider.c` does the same for the reviews and the ratings.
  `gs_odrs_provider_fetch_reviews_for_app_async()` makes the cache folder,
  reads the age of the cached file and parses it with
  `json_parser_load_from_mapped_file()`; `parse_reviews_cb()` writes it with
  `json_generator_to_file()`; `gs_odrs_provider_refresh_ratings_async()`,
  `gs_odrs_provider_refine_async()` and
  `gs_odrs_provider_invalidate_cache()` call
  `gs_utils_get_cache_filename()`. The fetch and the refresh were seen to
  run on the main thread; the rest was read in the code.
- `gs_plugin_flatpak_url_to_app_async()`
  (`plugins/flatpak/gs-plugin-flatpak.c`) makes its cache folder with
  `gs_utils_get_cache_filename()` on the main thread, where a `flatpak+https`
  link was seen to run it.

Progress:

- Cancel is the transaction's, as the percentage is.
  `gs_packagekit_helper_cb()` gives `PK_PROGRESS_TYPE_ALLOW_CANCEL` only to
  the app of the package named last, so an app installed with the packages
  it needs keeps Cancel sensitive until its own package is named. Read in
  the code.
- The install job of the PackageKit plugin uses one helper for the
  transaction of the packages and for that of the local files. With both in
  one job, the progress of each goes to the apps of the other. Read in the
  code.
- `proxy_member_cb()` (`lib/gs-store-runner.c`) averages over every package
  of an OS update each time one of them reports. When all of them report
  each percentage, which is what fixes the download of an OS update, a
  report costs 13 µs with 100 packages, 0.89 ms with 1000 and 7.8 ms with
  3000. Measured in a program with the real helper and apps and the
  runner's `observe_proxy()` and `proxy_member_cb()`, `gs_store_post()`
  replaced by a counter: 100 reports, timed around the callback, mean of the
  last of 3 runs, debugoptimized, 16 cores at a load of about 1.8. A running
  sum in `ProxyGroup` would make a report cost the same for any number.
- While an operation of a Flatpak transaction fetches its metadata,
  `_transaction_progress_changed_cb()`
  (`plugins/flatpak/gs-flatpak-transaction.c`) sets the progress of its own
  app to unknown. An app whose percentage follows the download of its
  runtime goes back to no percentage for a moment when its own operation
  starts. Read in the code, not seen.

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
- The unit tests reach the real session bus: the first `GFile` loads GVfs,
  which connects to it.
- `f14-updates-refresh-after-update` has a frame of 347 ms at the mark
  `update` in its first run, over the budget of 250 ms, and passes when it
  is run again. Seen with the flow run alone, headless, in a build with
  `-Dui_trace=true`.
- Three flows fail in a headless session made for these checks, which is
  not that of `run.sh --headless`: a compositor of its own and a bus which
  starts no service, as the machine has no `mutter`. Whether they fail with
  the runner of the repo was not checked.
  `f81-install-from-flatpakref-asks-flatpak`: the dialog asks "Add Software
  Repositories?", lists `only-runtime/repo` too, and the install does not
  end in 20 s. `f58-manual-critical-reminder` and
  `f62-one-update-notification-per-reconnect`: no notification is counted.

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
