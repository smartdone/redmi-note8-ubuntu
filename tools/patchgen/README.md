# tools/patchgen — scripts that produced some of kernel/patches/

The patches in `kernel/patches/` are the source of truth; these scripts are kept
to show how the larger edits were generated (each edits a pristine kernel tree;
`git diff` of the touched files gives the patch). Patches written by hand
(0001, 0003, 0004, 0007, 0008, 0009) have no script.

| Script | Patch |
|---|---|
| `0002-lm3697-feedback-fscurrent-boost.py`, then `0002-lm3697-linear-mapping.py` | `0002-leds-lm3697-*` |
| `0005-sm6125-mpss-wifi-nodes.py` (the `qcom,msa-fixed-perm` line it adds was removed again) | `0005-arm64-dts-qcom-sm6125-*` |
| `0006-ginkgo-enable-modem-wifi.py` | `0006-arm64-dts-qcom-ginkgo-*` (applied on top of 0001+0004) |
| `0010-ath10k-wcn3990-defer-vdev-start.py <tree>` | `0010-wifi-ath10k-*` |
| `0035-ov13855-driver.sh` (copies `files/ov13855.c`) | `0035-media-i2c-add-OmniVision-OV13855-driver` |
| `0036-camss-find-sensor-through-mux.py <tree>` | `0036-media-qcom-camss-*` |
| `0037-ginkgo-ov13855.py <tree>` | `0037-arm64-dts-qcom-ginkgo-*` (on top of 0033) |
| `0038-ov02a10-optional-reset.py <tree>` | `0038-media-i2c-ov02a10-*` |
| `0039-ginkgo-ov02a10.py <tree>` | `0039-arm64-dts-qcom-ginkgo-*` (on top of 0037) |
| `0040-s5kgm1-driver.sh` (copies `files/s5kgm1.c`) | `0040-media-i2c-add-Samsung-S5KGM1-driver` |
| `0041-ginkgo-s5kgm1.py <tree>` | `0041-arm64-dts-qcom-ginkgo-*` (on top of 0039) |

`mkpatch.sh <out.patch> <file>... -- <edit command>` (in the build container)
runs an edit step in `/work/linux` and writes the diff, leaving the tree as it
was. Remove the `.applied-*` stamp and reverse-apply an older version of a patch
before regenerating it.
