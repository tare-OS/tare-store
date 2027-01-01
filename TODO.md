# To do

What the memory-safety audit of December 2026 and the fixes after it left
open. Each entry says what is wrong, where, and what was checked. Line
numbers are those of `c59f3940a`. Remove an entry with the commit that
closes it.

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
