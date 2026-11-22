# AUR packaging

Geas goes onto the AUR as three packages, and each directory here carries the
PKGBUILD and the generated .SRCINFO its AUR repository is cut from, since an
AUR repository holds those two files and nothing else.

| Package | Builds from | For |
|---|---|---|
| `geas` | the tagged source tarball, `archive/refs/tags/vX.Y.Z.tar.gz` | the default, a release built on your own machine |
| `geas-bin` | the release tarball, `geas-lang-X.Y.Z-x86_64-linux.tar.gz` | a release with nothing compiled, the binary the release workflow built and gated |
| `geas-git` | the head of `main` | following the tree between releases |

So the three install exactly the same files, the compiler, the runtime and its
symlink, the headers, and the std modules, laid out by the one `make install`
target, and they conflict with each other. The source packages run `make quick` in their
check(), after holding the built binary to the version it is packaged as, and
`geas-bin` checks the version and the runtime symlink of the tarball it
was handed. `geas-git` reads its version from `git describe`, and before
the history carries any tag it falls back to `r<commits>.<hash>`.

## Layout the packages install

| Path | What |
|---|---|
| `/usr/bin/geas` | the compiler |
| `/usr/lib/libgeasrt.so.0` | the runtime, under the SONAME every module names |
| `/usr/lib/libgeasrt.so` | a symlink to `libgeasrt.so.0` for `-lgeasrt` |
| `/usr/include/geas/*.h` | the C ABI headers the emitted C compiles against |
| `/usr/share/geas/std/*.geas` | the std modules the loader's system probe finds |

The installed toolchain needs no environment variables: the compiler probes
for a repository checkout first and falls back to the system paths above.
`GEAS_ROOT` and `GEAS_HOME` still override both, in that order of specificity,
for out of tree development.

## Cutting a release

Now the order matters, since `geas` needs the tag on GitHub and
`geas-bin` needs the release tarball the tag's workflow attaches.

1. Bump `versionString` in `compiler/src/main.cpp`, the `pkgver` of
   `geas` and `geas-bin`, and add the CHANGELOG entry, all in the
   release commit, since check() refuses a binary whose version disagrees with
   the package.
2. Tag the release and push the tag, `git tag vX.Y.Z && git push origin vX.Y.Z`.
   The release workflow in `.github/workflows/release.yml` runs
   `packaging/release.sh` on that tag and attaches
   `geas-lang-X.Y.Z-x86_64-linux.tar.gz` and its `.sha256` to the release, so
   wait for it to go green before the `-bin` step.
3. For each package, clone its AUR repository and copy the files in:

   ```sh
   git clone ssh://aur@aur.archlinux.org/geas.git
   cp packaging/aur/geas/PKGBUILD geas/
   cd geas
   ```

   and the same for `geas-bin` and `geas-git`.
4. The PKGBUILDs in this repository carry `SKIP` for the tarball hashes, since
   the hash only exists once the tag does, so pin the real ones in the AUR
   copies of `geas` and `geas-bin` and regenerate the metadata. The
   hash `updpkgsums` writes for `-bin` must match the `.sha256` on the release.

   ```sh
   updpkgsums
   makepkg --printsrcinfo > .SRCINFO
   ```

   `geas-git` keeps `SKIP`, a git source has no fixed hash, and needs only
   the .SRCINFO regenerated when its PKGBUILD changes.
5. Build each once from scratch to prove it, and lint it:

   ```sh
   makepkg -sfc
   namcap PKGBUILD *.pkg.tar.zst
   ```

6. Commit PKGBUILD and .SRCINFO to each AUR repository and push,
   `git add PKGBUILD .SRCINFO && git commit -m "vX.Y.Z" && git push`.

## The geas package

`geas` is the package already on the AUR, so a new version is pushed to it as usual, while `geas-git` and `geas-bin` are new packages.

## Version bump checklist

- `versionString` in `compiler/src/main.cpp`
- `pkgver` in `geas/PKGBUILD` and `geas-bin/PKGBUILD`, with `pkgrel=1`
- the placeholder `pkgver` in `geas-git/PKGBUILD`, which `pkgver()`
  rewrites at build time anyway
- the `.SRCINFO` of every directory, `makepkg --printsrcinfo > .SRCINFO`
- the CHANGELOG entry
- `pkgrel` alone climbs when the packaging changes and upstream does not
