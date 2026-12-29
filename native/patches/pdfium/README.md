# PDFium fork patches

Patches in this directory are applied in filename order by
`native/build-native.sh` after `native/fetch-sources.sh` checks out the pinned
PDFium revision. Already-applied patches are skipped using `git apply
--reverse --check`.

Keep patches small, reviewed, and owned by a single feature area so multiple
agents can work on separate patch files without overlapping.

Naming:

```text
0001-<area>-<short-description>.patch
```

Feature areas:
- `text-runs`: existing text object inspection and replacement internals
- `save`: incremental/full save and encryption fixes
- `signatures`: signature coverage/revision metadata if public APIs are not enough
