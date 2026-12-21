# GitHub port updates

The installed-port detail dialog offers **GitHub update** for registered ports
with an NRO. Twelve reviewed migrations remain supported, and the generic
updater can check any registered port using a matching GitHub project.

## Generic release comparison

- Discover GitHub repositories through PortZone's public Sphaira catalog, using
  the registered executable path (with its basename as a discovery fallback).
  The user can enter a repository and exact installed release tag when the
  source is missing or ambiguous. A discovered match is not proof of identity.
- Fetch the original and latest stable GitHub release metadata, select a unique
  Switch NRO or ZIP asset and verify GitHub's published SHA-256 digest.
- Compare the original release executable to the installed NRO by SHA-256.
  Compare both complete archive inventories by relative path, size and CRC32.
- Inspect the live installed directory for external data. Validate old bundled
  asset files before replacing them, and reject overwrites of untracked files.
- Apply compatible NROs, precompiled DKSH/known shader binaries, and bundled
  asset/configuration additions or changes. Separately published, authenticated
  shader binaries are included in the same staged transaction. Preserve player data and prior
  configuration copies. Record both the upstream repository and exact tag so
  later releases can be compared without guessing their version format.
- Report removed files, changed files outside the program directory, modified
  local assets and unverified external game/converted packs for manual review.
  An external generated game pack needs a reviewed migration; its compatibility
  cannot be determined from the NRO filename or the archive list.

The original reviewed migration recipes still pin the exact upstream release,
filename and SHA-256. A changed upstream tag can use the generic comparison
rather than blindly applying a stale recipe. Normal extraction, rename and
registry-write failures roll back. Abrupt power-loss recovery is not implemented;
`.github-old` or `.github-new` files block retries until recovered.

## Host verification

Compile the regression drivers with a C++17 compiler and zlib:

```sh
g++ -std=c++17 -Wall -Wextra pctest/test_github_port_update.cpp \
  source/utils/zip_reader.cpp source/utils/hash_utils.cpp -lz -o /tmp/github-port-test
/tmp/github-port-test

g++ -std=c++17 -Wall -Wextra -I_external/borealis/library/include \
  pctest/test_github_port_generic.cpp source/utils/zip_reader.cpp \
  source/utils/hash_utils.cpp -lz -o /tmp/github-port-generic-test
/tmp/github-port-generic-test
```

Pass PortZone's `store/sphaira.json` to the generic driver to test source
resolution for every index entry. To test actual release archive comparisons:

```sh
/tmp/github-port-generic-test old.zip new.zip old.zip new.zip cvhd.nro ready /tmp/cvhd-test
```

The original reviewed recipe driver additionally tests checksum verification,
rollback and preservation of an external dummy game asset. The generic driver
checks source ambiguity, migration detection, original NRO identity, modified
local assets and installation of verified package changes. Both operate on
public release files or synthetic fixtures; actual game data is not needed.

On December 21, 2026 the English TorrentShopNX catalog listed 345 entries in its
NRO + homebrew-genre collection. The PortZone source index contained 450 valid
Switch NRO/ZIP candidates, with 434 unambiguous exact marker entries (279 NRO releases and 171 ZIP recipes). These are
source-index counts, not a proven mapping of all 345 TorrentShopNX packages.

The generic host tests verified archive comparisons and updates with Burnout 3,
Castlevania HD and Hard Corps. Mass Effect's changed optional forwarder and
configuration are reported as a migration. A synthetic archive pair exercises
bundled package/config and shader replacement and external/modified asset
blocking. A separate standalone NRO + shader asset fixture also verifies
the combined transaction and registry-failure rollback. Original twelve migration recipes remain available. Full NRO linking
and physical console verification remain separate requirements.
