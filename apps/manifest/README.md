# afon-manifest

`afon-manifest` creates and verifies deterministic SHA-256 manifests for
regular files in a directory tree.

```sh
afon-manifest create --workers 4 /data /backups/data.afon
afon-manifest verify --workers 4 /data /backups/data.afon
```

Verification reports added, removed, changed, and unreadable paths. It exits
with status `0` when the tree matches, `3` when differences are found, `2` for
invalid command-line input, and `1` for manifest or filesystem errors.

The format begins with `AFON-MANIFEST`, version `1`, and algorithm `SHA-256`.
Each following record contains a lowercase digest, decimal byte size, and a
canonical percent-encoded relative path separated by tabs. Records are sorted
by encoded path, making output byte-for-byte reproducible across worker counts.
Symlinks are excluded and parsed paths may not be absolute or contain `..`.

When the manifest file is inside the scanned root, the CLI excludes that exact
path from creation and verification.
