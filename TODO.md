# To do

What the memory-safety audit of December 2026 and the fixes after it left
open. Each entry says what is wrong, where, and what was checked. Line
numbers are those of `c59f3940a`. Remove an entry with the commit that
closes it.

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
