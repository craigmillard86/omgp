# Changelog entries

Every pull request adds ONE file here, named `<YYYY-MM-DD>-<branch with / replaced by ->.md`, with the
day the branch was opened. Content: a single line saying what changed for a reader of the repo (not
how), plus the issue it serves, e.g.

```
Event drains no longer have unconditional priority: a floor guarantees discovery work a slot (#710).
```

Why one file per PR: it never conflicts with another PR's entry (unlike a single CHANGELOG), and a
release note is `cat` of the files since the last tag. There is no CI check for it; the reviewer
asks for a missing one. A PR that only changes this directory is exempt.
