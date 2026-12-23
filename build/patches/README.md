# Echo Dot playback on LibreEcho 0.14.7

[The upstream startup fix](https://github.com/aslater3/LibreEcho-Platform/pull/386)
keeps playback paused while the codec unmutes. The first 1,024 silent frames
and 2,048 audio frames are queued together before the speaker starts. This
prevents the engine from running out of audio during a slow unmute.

The patch carries the engine change and regression tests from LibreEcho-Platform
commit `fb945721ca7edf514417254dd0eb633ed63fc66d`. It is for local builds based
on 0.14.7. The 0.14.8 release branch already includes it.

From the product repository root, with `LIBREECHO_TOOLING_SRC` pointing to a
Platform clone, create a separate checkout for the patched build.

```sh
patch="$PWD/build/patches/dot-speaker-start.patch"
target="$(dirname "$LIBREECHO_TOOLING_SRC")/dot-playback-platform"
git -C "$LIBREECHO_TOOLING_SRC" worktree add -b fix/dot-playback-backport \
  "$target" cdec538ed1f45b5913474c2a29dcc7b6265c126a &&
git -C "$target" am "$patch" &&
export LIBREECHO_TOOLING_SRC="$target"
```

On a Linux build host, run the playback regression tests with
`python3 -B "$LIBREECHO_TOOLING_SRC/tools/mt8163-arm32/airplay/test_audio_engine_sendspin.py"`.
The hosted workflow continues to resolve Platform from its matching branch.
