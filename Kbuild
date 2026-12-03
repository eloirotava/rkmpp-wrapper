# rkmppw: driver MPP da Rockchip (drivers/video/rockchip/mpp do develop-6.1,
# intocado) para kernel atual, so com os blocos de video do RK3228/RK3229:
# VPU2 (vdpu2/vepu2) e o decodificador RKVDEC (H.264/HEVC/VP9).
obj-m := rkmppw.o
rkmppw-y := mpp_service.o mpp_common.o mpp_iommu.o \
	    mpp_rkvdec.o mpp_vdpu2.o mpp_vepu2.o compat/shims.o

# Blocos ligados (o Makefile da Rockchip usa CONFIG_ROCKCHIP_MPP_*). O RKVDEC
# do RK322x usa a variante rk3328 do MPP (com o contorno do HEVC do rk322x),
# que so entra na tabela de compatible com CONFIG_CPU_RK3328.
MPPW_CFG := -DCONFIG_ROCKCHIP_MPP_SERVICE=1 -DCONFIG_ROCKCHIP_MPP_PROC_FS=1 \
	    -DCONFIG_ROCKCHIP_MPP_RKVDEC=1 -DCONFIG_CPU_RK3328=1 -DCONFIG_CPU_RK3399=1 \
	    -DCONFIG_ROCKCHIP_MPP_VDPU2=1 -DCONFIG_ROCKCHIP_MPP_VEPU2=1

ccflags-y += -I$(src) -I$(src)/compat/include -I$(src)/include \
	     $(MPPW_CFG) -DMPP_VERSION="\"rkmppw $(shell cat $(src)/ORIGEM.txt 2>/dev/null | grep -oE '[0-9a-f]{12}' | head -1)\""
CFLAGS_mpp_service.o := -include $(src)/compat/compat.h
CFLAGS_mpp_common.o  := -include $(src)/compat/compat.h
CFLAGS_mpp_iommu.o   := -include $(src)/compat/compat.h
CFLAGS_mpp_rkvdec.o  := -include $(src)/compat/compat.h
CFLAGS_mpp_vdpu2.o   := -include $(src)/compat/compat.h
CFLAGS_mpp_vepu2.o   := -include $(src)/compat/compat.h
