# GitHub port updates (initial implementation)

The installed-port detail dialog offers **GitHub update** when its registered
version and executable match a reviewed migration in `source/catalog/github_port_recipe.hpp`.
The current GitHub release is checked before downloading. Each recipe pins the
release tag, filename and SHA-256. A new upstream release requires a review of
its file and asset compatibility before the recipe can be updated.

The existing HTTP downloader and ZIP reader are reused. Only explicitly named
update files, or `.dksh` files under the reviewed `shaders/` directory, are
staged and committed. Other archive entries are ignored. Game data, saves and
forwarders are not selected. Updated TOML files retain a previous copy. Releases
are recorded in the existing installed-port manifest; the torrent hash is cleared
because it does not identify the new GitHub release. When the original NRO hash
is available it must match. Otherwise the button explicitly reports the weaker
identity evidence before asking the user to start the update.

This initial implementation has twelve migration recipes. It does not generate
new game packs for the older Sonic Adventure 2 or Ridge Racer 6 versions. An
interrupted process can leave `.github-old` or `.github-new` files that must be
recovered before retrying. It rolls back an ordinary extraction, rename or
registry-write failure; abrupt power-loss recovery is not implemented.

## Host verification

Build the regression driver on a host with g++ and zlib:

```sh
g++ -std=c++17 -Wall -Wextra pctest/test_github_port_update.cpp \
  source/utils/zip_reader.cpp source/utils/hash_utils.cpp -lz -o /tmp/github-port-test
/tmp/github-port-test
```

To test the actual release asset, pass its repository, asset path and an empty
temporary destination. The driver validates the asset's SHA-256, forces a registry
failure and checks rollback, then installs the asset and verifies the dummy game
file remains unchanged. It never needs actual game content.

```sh
/tmp/github-port-test rashevskyv/cvhd-recomp cvhd-0.316.7794b47-switch.zip /tmp/cvhd-test
```

The recipe versions and checksums were taken from the listed public GitHub
releases on December 21, 2026. A successful host archive test does not establish
performance, game data compatibility, or console gameplay.
