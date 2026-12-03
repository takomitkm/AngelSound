# SAF fault provider

A deliberately broken Storage Access Framework provider for testing how
AngelSound behaves when a recordings folder misbehaves. It is a test tool, not
part of the app, and is built on demand only.

## Build

```sh
# needs an Android SDK with platform 35
export ANDROID_HOME=/path/to/sdk
tools/saf-fault-provider/build.sh
# -> tools/saf-fault-provider/build/saf-fault-provider-debug.apk
```

Or trigger the `SAF fault provider` workflow on GitHub and download the
artifact.

## Use

The whole matrix is automated by `tools/saf_matrix.py` (see below). To drive it
by hand:

```sh
adb install -r tools/saf-fault-provider/build/saf-fault-provider-debug.apk
# In AngelSound: Folder -> "SAF Faults" -> use this folder
# Switch the injected fault:
adb shell am start -a moe.aimo.saffault.SET -e fault write_throw
```

Faults: `none`, `create_null`, `write_short`, `write_throw`, `delete_throw`,
`list_throw`, `read_throw`.

## Automated matrix

`tools/saf_matrix.py` installs nothing itself; it drives an already-installed
app and provider:

```sh
py tools/saf_matrix.py devices                    # which device is picked
py tools/saf_matrix.py install path/to/app.apk    # MIUI-safe install
py tools/saf_matrix.py setup                      # pick the folder (one human tap may be needed)
py tools/saf_matrix.py run                        # all faults, PASS/FAIL per fault
py tools/saf_matrix.py fault write_throw          # switch one fault
```

It records and stops with the keyboard shortcuts (R / S), because the app draws
with SDL and uiautomator cannot see its buttons. Pass `-s SERIAL` when more than
one device is attached.

## What each fault checks

| Fault | Expected app behaviour |
|---|---|
| `none` | normal save/list/play/delete (control run) |
| `create_null` | save reports failure, no take added, staged file kept |
| `write_short` | save reports failure (close sees a short file), no take added |
| `write_throw` | save reports failure, the incomplete document is removed |
| `delete_throw` | delete reports failure, the take stays in the list |
| `list_throw` | the list shows an error, the app does not crash |
| `read_throw` | play reports failure, the app does not crash |
