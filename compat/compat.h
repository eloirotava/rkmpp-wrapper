/* SPDX-License-Identifier: GPL-2.0 */
/*
 * Camada de compatibilidade do rkmppw: incluida a forca nos .c do MPP da
 * Rockchip (vendor/, intocado) para compilar e rodar num kernel atual.
 */
#ifndef RKMPPW_COMPAT_H
#define RKMPPW_COMPAT_H

#include <linux/version.h>
#include <linux/kconfig.h>

/*
 * CONFIG_ROCKCHIP_PM_DOMAINS: o mainline tem a opcao mas nao a API privada
 * que o pm_domains.h da Rockchip declara com ela ligada; aqui fica
 * "desligada" e o header usa os stubs dele.
 * CONFIG_PM_DEVFREQ: sem regulador vcodec dedicado no RK322x, o rkvdec_3328
 * deixa dec->devfreq == NULL e pula o ajuste de clock se CONFIG_PM_DEVFREQ
 * estiver ligada; desligando aqui, ele usa mpp_clk_set_rate normalmente.
 * CONFIG_ROCKCHIP_IOMMU fica ligada: o rockchip_iommu.h da Rockchip declara
 * rockchip_iommu_enable/disable/..., que o compat/shims.c implementa sobre o
 * rk_iommu do mainline (o MPP depende delas apos cada reset).
 */
#undef CONFIG_ROCKCHIP_PM_DOMAINS
#undef CONFIG_ROCKCHIP_PM_DOMAINS_MODULE
#undef CONFIG_PM_DEVFREQ

#include <linux/types.h>
#include <linux/gfp.h>
#include <linux/device.h>
#include <linux/platform_device.h>
#include <linux/iommu.h>
#include <linux/dma-buf.h>
#include <linux/kref.h>

/*
 * O MPP inclui o rockchip_sip.h da Rockchip (linux/rockchip/) e o do mainline
 * (soc/rockchip/), que redefinem share_page_type_t. Vale o da Rockchip; a
 * guarda do header do mainline fica definida para ele ser pulado.
 */
#define __SOC_ROCKCHIP_SIP_H

/* 6.13: MODULE_IMPORT_NS recebe string. */
#define DMA_BUF "DMA_BUF"

/* 6.4: class_create perdeu o "owner" (THIS_MODULE). */
#define class_create(owner, name) class_create(name)

/*
 * 6.3: iommu_map ganhou o gfp. ATOMIC porque o contorno do rk322x
 * (rkvdec_3328_iommu_hdl) mapeia de dentro da interrupcao do IOMMU.
 */
#define iommu_map(dom, iova, paddr, size, prot) \
	iommu_map(dom, iova, paddr, size, prot, GFP_ATOMIC)

/*
 * No ARMv7 sem coerencia de cache (Cortex-A7), DMA_FROM_DEVICE chama
 * v7_dma_inv_range e descarta linhas sujas da CPU (como o endereco da
 * scaling list gravado pelo kernel em fill_scaling_list_pps). Forcar
 * DMA_BIDIRECTIONAL garante clean+invalidate correto.
 */
static inline int rkmppw_begin_cpu(struct dma_buf *dmabuf,
				   enum dma_data_direction dir)
{
	return dma_buf_begin_cpu_access(dmabuf, DMA_BIDIRECTIONAL);
}

static inline int rkmppw_end_cpu(struct dma_buf *dmabuf,
				 enum dma_data_direction dir)
{
	return dma_buf_end_cpu_access(dmabuf, DMA_BIDIRECTIONAL);
}

#define dma_buf_begin_cpu_access(b, d) rkmppw_begin_cpu(b, d)
#define dma_buf_end_cpu_access(b, d)   rkmppw_end_cpu(b, d)

/*
 * Sincroniza buffers pequenos (bitstream/SPS/PPS/RPS/CABAC) reutilizados da
 * sessao DMA quando a libmpp cai no heap "system" (cacheavel) do mainline.
 */
struct sg_table;
void rkmppw_sync_reuso(struct device *dev, struct sg_table *sgt, size_t size);
#define kref_get_unless_zero(r) \
	(kref_get_unless_zero(r) ? \
	 (rkmppw_sync_reuso(dma->dev, buffer->sgt, buffer->size), 1) : 0)

/*
 * Fault handler do IOMMU (compat/shims.c). O handler da Rockchip recebe em
 * "status" o registrador STATUS do IOMMU (de onde tira o bus id: 2 = pre-fetch
 * de colmv do HEVC do rk322x); o rk_iommu do mainline so passa leitura/escrita.
 * Um trampolim le o STATUS real e chama o handler da Rockchip. E o mainline
 * so aceita instalar o handler uma vez por dominio: o MPP troca a cada tarefa.
 */
struct platform_device;
void rkmppw_anota_iommu(struct platform_device *iommu_pdev, struct device *mestre);
void rkmppw_set_fault_handler(struct iommu_domain *domain,
			      iommu_fault_handler_t handler, void *token);
#define iommu_set_fault_handler(d, h, t) rkmppw_set_fault_handler(d, h, t)

/*
 * iommu_group_default_domain() nao e exportado no mainline. No arm32,
 * rkmppw_dominio() tambem:
 * 1) ajusta max_seg_size para 4 GiB (evitando que arm_iommu_map_sg quebre
 *    quadros de video em fatias desconexas de 64 KiB);
 * 2) reserva os primeiros 64 KiB de IOVA para nunca entregar IOVA == 0;
 * 3) cria e anexa um dma_iommu_mapping compartilhado quando vdpu+vepu dividem
 *    o mesmo IOMMU (grupo com 2 dispositivos, onde o arm_setup_iommu_dma_ops
 *    do mainline falha).
 */
struct iommu_domain *rkmppw_dominio(struct device *dev);
void rkmppw_solta_grupo(struct iommu_group *group);

#define iommu_group_default_domain(group) \
	(rkmppw_anota_iommu(pdev, dev), rkmppw_dominio(dev))

static inline void rkmppw_iommu_group_put(struct iommu_group *group)
{
	rkmppw_solta_grupo(group);
	iommu_group_put(group);
}
#define iommu_group_put(g) rkmppw_iommu_group_put(g)

/*
 * Com vdpu+vepu no mesmo iommu_group (vpu_mmu), platform_dma_configure()
 * bloqueia o probe do segundo dispositivo (-EBUSY) se driver_managed_dma for
 * false. Marcando driver_managed_dma nos subdrivers e mantendo o dominio
 * compartilhado anexado ate o rmmod, ambos sobem e operam juntos.
 */
static inline int rkmppw_platform_driver_register(struct platform_driver *drv)
{
	drv->driver_managed_dma = true;
	return platform_driver_register(drv);
}
#undef platform_driver_register
#define platform_driver_register rkmppw_platform_driver_register

#define iommu_detach_group(dom, grp) do { (void)(dom); (void)(grp); } while (0)

/*
 * Power domain: no kernel Rockchip o MPP liga/desliga o dominio direto no
 * PMU. No mainline isso e do genpd, via runtime PM do proprio dispositivo
 * (pm_runtime_get/put, que o MPP ja chama); aqui as chamadas diretas viram
 * "ok, ja esta ligado".
 */
static inline int rockchip_pmu_pd_on(struct device *dev) { return 0; }
static inline int rockchip_pmu_pd_off(struct device *dev) { return 0; }
static inline bool rockchip_pmu_pd_is_on(struct device *dev) { return true; }

#endif /* RKMPPW_COMPAT_H */
