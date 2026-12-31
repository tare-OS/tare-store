# To do

What the memory-safety audit of December 2026 and the fixes after it left
open. Each entry says what is wrong, where, and what was checked. Line
numbers are those of `c59f3940a`. Remove an entry with the commit that
closes it.

## Bugs

### The flow checker does not see the store's own warnings

Invariant I4 of the flow tests fails a flow when a line on stderr has
`WARNING`, `CRITICAL`, `ERROR` or `Bail out!` in it
(`tests/flows/check.py:547`). The store's log writer prints its warnings
and criticals without the level, as the time, the domain and the message
(`lib/gs-debug.c:97-115`), so I4 matches none of them.

Seen: flow F72 passed on the safety dialog with the bug it was written
for, while GTK warned on stderr that it could not set the row's text from
markup. The flow now reads the row's text instead.

To fix it, have the log writer print the level, or have the checker read
the levels some other way. Either will turn up warnings in flows that pass
today; each one needs a fix or a line in `tests/flows/stderr.ignore`.

### The install prompt decides "third party" by the origin alone

`gs_common_app_is_from_official_repository()` (`src/gs-common.c:212`)
matches the app's origin against the setting `official-repos`. It picks
the title of the prompt shown before a non-free install or before a
repository is enabled: "Install Software?" or "Install Third-Party
Software?" (`src/gs-common.c:266-276`).

A source writes its own origin, so a source that calls itself Debian gets
the first title. The rest of the store no longer trusts the origin for
this: a package is official only from a source signed by a key in
`official-repos-keyrings`, which the provenance plugin records as
`GS_APP_QUIRK_PROVENANCE`. The prompt should ask for that quirk.

Not reproduced in a run; read from the code.

### The same prompt takes the app's and the source's name for markup

The body of that prompt is shown as markup
(`src/gs-common.c:329`), and the name of the app and the name of its
source are put into it as they are (`src/gs-common.c:279-300`). Both come
from the source. A name with "&" or "<" breaks the text, and one with tags
could show a link of the source's choosing in a prompt about trust.

Escape both with `g_markup_escape_text()` before they go in. The safety
dialog had the same bug and has flow F72 for it; this prompt has no flow.

Not reproduced in a run; read from the code.

### A repository is official by its ID alone

The provenance plugin marks a repository as official when its ID matches
`official-repos` (`plugins/core/gs-plugin-provenance.c`, the branch for
`AS_COMPONENT_KIND_REPOSITORY`). The signature check covers packages, not
repositories. The Software Repositories dialog reads the mark to decide
which repositories cannot be turned off or removed
(`src/gs-repo-row.c:99`).

Not checked: whether a repository can choose an ID that matches, and what
the dialog then lets through.

### An extras request with nothing usable in it

A request to install codecs, fonts or the like in which every entry is
malformed, or an empty request, ends on the "no results" page with a link
that reads `(null)`, and logs one critical. `build_no_results_label()`
asks the last row for the link when there is no row
(`src/gs-extras-page.c:629`).

Reproduced on the sanitizer build during the audit; the store stays up.
The page should say that the request named nothing, without a link.

### The Flatpak plugin's catalogue keeps components without an ID

A component with an empty `<id/>` crashed the store through the appstream
plugin; that plugin now drops such components as it builds its silo
(`b50923b7d`). The Flatpak plugin builds a silo of its own
(`plugins/flatpak/gs-flatpak.c`, from line 1331) and has no such filter.

Not checked: whether a remote's catalogue with such a component reaches
the same crash.

### A 12-byte leak in the app query

The unit test `app-query-key` fails under the address sanitizer with a
12-byte leak in `lib/gs-app-query.c`. Found in the audit and not looked
into since.

## Limits of the signature check

These follow from how the check works. Each is a decision to take, not a
defect to patch.

- An installed package whose version is in no index any more has the
  origin `local` in PackageKit. When another package of the app names a
  signed source, as an update does, the app is official. So an installed
  package from elsewhere, with a package of the same name in Debian, is
  shown as Debian's.
- For the same reason an installed package that no official source offers
  any more is shown as a third party's, even if it came from Debian.
- The signed sources are read again when apt's lists change or the setting
  does. A keyring that changes on disk without either is noticed at the
  next start.
- The check reads the `Release` files as apt does and names sources as
  PackageKit's apt backend does. A change in either can make the check
  wrong. The unit tests in `plugins/packagekit/tests/packagekit.c` hold
  what both do today; nothing compares them with apt or PackageKit
  themselves.
