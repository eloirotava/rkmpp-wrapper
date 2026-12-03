# rkmpp-wrapper

The **Rockchip MPP kernel driver** (`drivers/video/rockchip/mpp` from the
Rockchip `develop-6.1` kernel), **unmodified**, running on a current mainline
kernel (Armbian, `armhf`) on RK3228/RK3229, so that Rockchip's own userspace
(`librockchip_mpp`) can use the hardware video blocks.

`vendor/` is the Rockchip source exactly as published (see `ORIGEM.txt` for
repository, branch and commit), plus the private headers it includes
(`vendor/include/`, from the same kernel). Everything that depends on the new kernel
lives in `compat/`, one small build-time patch, and a Device Tree overlay.

## What is built

One module, `rkmppw.ko`, with the blocks present on RK3228/RK3229:

- **RKVDEC** — H.264 / HEVC / VP9 decoder (RK3328 variant, which carries
  Rockchip's RK322x HEVC workaround);
- **VPU2** — `vdpu2` decoder and `vepu2` encoder.

## What had to change

| where | what | why |
|---|---|---|
| `patches/0001-remove-void-e-fd_file.patch` | `void` platform `.remove`; `fd_file()` | driver-core (6.11) and `struct fd` (6.12) changes |
| `compat/compat.h` | Rockchip-only Kconfig symbols switched off so the vendor headers use their stubs (PM domains, devfreq); old kernel APIs mapped to current ones | the mainline kernel has the options but not Rockchip's private APIs |
| `compat/shims.c` | `rockchip_iommu_enable/disable/...` on top of the mainline `rk_iommu`; other Rockchip-private helpers | the MPP driver re-enables its IOMMU after every reset through these calls |
| `dts/rk3229-mpp.dts` | overlay that disables the mainline `vpu`/`vdec` nodes and adds the vendor `mpp-srv`, VPU2 (`vepu`/`vdpu`, sharing one IOMMU) and `rkvdec` nodes on the mainline clocks, resets and IOMMUs | mainline describes these blocks for its own `hantro`/`rkvdec` drivers |

`compat/compat.h` explains each switched-off option: e.g. without a
dedicated `vcodec` regulator on RK322x, `CONFIG_PM_DEVFREQ` would leave
`dec->devfreq == NULL` and skip clock scaling, so it is turned off and the
driver uses `mpp_clk_set_rate` directly.

## Userspace

Use Rockchip's MPP library: <https://github.com/rockchip-linux/mpp>
(Apache-2.0). It is not included here.

## Build

```sh
make KDIR=/path/to/kernel/build ARCH=arm CROSS_COMPILE=arm-linux-gnueabihf-
# -> build/rkmppw.ko (and build/rkmppw-s.ko, debug info stripped)
dtc -@ -I dts -O dtb -o rk3229-mpp.dtbo dts/rk3229-mpp.dts
```

Merge the overlay into the board DTB (`fdtoverlay`). The overlay disables
the mainline `vpu`/`vdec` nodes, so `hantro` and `rkvdec` do not bind.

## Known limitations

- Tested on one RK322x TV box with Armbian (kernel 7.3.6, `armhf`).
- The JPEG encoder path does not work on that box: its efuse identifies the
  SoC as RK3228, whose VPU2 lacks it.
- Only one driver per hardware block at a time.

## License

GPL-2.0, as the Rockchip sources.
