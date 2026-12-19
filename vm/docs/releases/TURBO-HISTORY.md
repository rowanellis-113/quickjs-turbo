# Reviewing the QuickJS-Turbo history

GitHub counts contributions from the default branch. Importing QuickJS-NG
with its Git parents also brings those authors into Turbo's history.
The candidate uses two source snapshots at the original import points.

| QuickJS-NG source and authors | First Turbo commit using that source | Snapshot |
| --- | --- | --- |
| [bf8988fc](https://github.com/quickjs-ng/quickjs/commits/bf8988fc401e737f9946cd10a3463b48aab0fd7e/) | `288feb21` | `59d8913c` |
| [7b5f588e](https://github.com/quickjs-ng/quickjs/commits/7b5f588e0f9b643e2996f291bfc861abeaceddc2/) | `70e22016` | `0fe48828` |

Each snapshot records the upstream commit and reuses its complete tree,
including [LICENSE](../../../LICENSE). The second snapshot descends from the
first. Turbo commits retain their trees, parent order, author and committer
fields, dates, messages and co-author trailers. Changing a parent changes the
commit ID. Verify signatures and release attestations against the original
commits and tags.

## Reproduce the candidate

Run from the root of a full clone containing the original release tag.
The script builds a temporary bare repository and leaves local branches,
tags and the working tree alone. The optional bundle must have a new filename.

```sh
git fetch origin refs/heads/review/turbo-history-v0.18.0-turbo.4
python3 -B vm/ci/turbo_history.py v0.18.0-turbo.4 --expect FETCH_HEAD --bundle turbo.bundle
git bundle verify turbo.bundle
git diff --exit-code v0.18.0-turbo.4 FETCH_HEAD
```

For `v0.18.0-turbo.4`, the original tip `c5b166d0` and reproduced tip
`cb6c692b` have the same tree, `53d6ce9d`. The candidate contains 321 Turbo
commits and two snapshots. The bundle exports only `refs/heads/turbo-history`.

## Before changing the default branch

Merging the tooling PR leaves the default branch's ancestors in place.
If the original branch advances, regenerate the candidate from the new tip
and repeat the tree and CI checks. Keep a backup of the original refs. Keep
published tags at their signed or attested commits. Reapply open changes on
the new base and compare patches and merge trees before switching.

Merging a branch based on the old history would bring the old ancestors back.
For later upstream updates, import a source snapshot or patch and record the
upstream revision, authorship and license. For the first release after a
switch, compare against the matching candidate commit for the previous tag.
