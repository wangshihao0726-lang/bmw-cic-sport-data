# Model-specific diagnostics for issues #15, #16 and #19

Only use the build recommended for your exact vehicle and firmware. Do not install while driving, while the CIC is restarting on its own, or while power is unstable. Back up the working package, configuration and logs first. The F02 build is for diagnosis only. See the release notes and the README in each ZIP before using it.

Each patch applies independently to the clean v1.1.10 source at e5e4247ce2204971ac0926ff6c3200cd5adf3dda. The project LICENSE applies. These patches must not be stacked. Use one clean checkout for each patch. The v1.1.11 standard release is maintained separately.

| Patch | Target | Purpose |
| --- | --- | --- |
| I15T1.patch | F02 760Li N74 with stable CIC only | Isolate reboots with manual foreground polling |
| M57T1.patch | E60 535d or E61 525d M57 | Identify the controller and export a short report |
| I19T1.patch | B1107-501-1121A Build 11 on CIC HIGH | Check the clock slot and split pane |

For example, use a clean checkout of this tag for the M57 build. Select the matching single patch, set QNX_ROOT to the QNX 6.3 toolchain and follow the project build prerequisites.

~~~sh
git apply --check field-tests/M57T1.patch
git apply field-tests/M57T1.patch
python3 -B tools/build.py --sh4 --qnx-root "$QNX_ROOT"
~~~

Check the build identifier in SDATA/README.txt inside the resulting out/BMW-CIC-SportData-Install.zip before use. The release assets have model-specific names. The base checkout without a patch builds stock v1.1.10.
