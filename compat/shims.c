// SPDX-License-Identifier: GPL-2.0
/*
 * Funcoes do kernel Rockchip que o MPP usa e o mainline nao tem (ou tem com
 * outro comportamento). Este arquivo NAO inclui compat/compat.h: chama as
 * funcoes reais do kernel.
 */
#include <linux/module.h>
#include <linux/iommu.h>
#include <linux/dma-mapping.h>
#include <linux/dma-map-ops.h>
#include <linux/io.h>
#include <linux/platform_device.h>
#include <linux/spinlock.h>
#include <linux/sizes.h>
#ifdef CONFIG_ARM_DMA_USE_IOMMU
#include <asm/dma-iommu.h>
#endif

MODULE_DESCRIPTION("Rockchip MPP (VPU) vendor driver wrapped for a current kernel");

void rkmppw_anota_iommu(struct platform_device *pdev, struct device *mestre);
struct iommu_domain *rkmppw_dominio(struct device *dev);
void rkmppw_solta_grupo(struct iommu_group *group);
void rkmppw_set_fault_handler(struct iommu_domain *domain,
			      iommu_fault_handler_t handler, void *token);
void rkmppw_sync_reuso(struct device *dev, struct sg_table *sgt, size_t size);

/* Registradores do rk_iommu (drivers/iommu/rockchip-iommu.c) */
#define RK_MMU_STATUS			0x04
#define RK_MMU_PAGE_FAULT_ADDR		0x0C
#define RK_MMU_STATUS_PAGE_FAULT_ACTIVE	BIT(1)

#define MAX_IOMMU	4
#define MAX_BASES	2
#define MAX_MESTRES	3

/* bases de registrador e mapping compartilhado de cada IOMMU usado pelo MPP */
static struct {
	struct device *dev;
	void __iomem *base[MAX_BASES];
	int n;
	struct device *mestre[MAX_MESTRES];	/* vdpu+vepu dividem um IOMMU */
#ifdef CONFIG_ARM_DMA_USE_IOMMU
	struct iommu_group *shared_group;
	struct dma_iommu_mapping *shared_map;
	int shared_refs;
	struct device *shared_mestre[MAX_MESTRES];
	const struct dma_map_ops *orig_dma_ops[MAX_MESTRES];
#endif
} iommus[MAX_IOMMU];

#ifdef CONFIG_ARM_DMA_USE_IOMMU
static const struct dma_map_ops *arm_iommu_dma_ops;
#endif

/* handler/token atuais da Rockchip, por dominio */
static struct {
	struct iommu_domain *domain;
	iommu_fault_handler_t handler;
	void *token;
} fhs[MAX_IOMMU];

static DEFINE_SPINLOCK(lock);

static int iommu_do_mestre(struct device *mestre)
{
	int i, k;

	for (i = 0; i < MAX_IOMMU; i++)
		for (k = 0; k < MAX_MESTRES; k++)
			if (iommus[i].dev && iommus[i].mestre[k] == mestre)
				return i;
	return -1;
}

static void anota_mestre(int i, struct device *mestre)
{
	int k;

	for (k = 0; k < MAX_MESTRES; k++) {
		if (iommus[i].mestre[k] == mestre)
			return;
		if (!iommus[i].mestre[k]) {
			iommus[i].mestre[k] = mestre;
			return;
		}
	}
}

void rkmppw_anota_iommu(struct platform_device *pdev, struct device *mestre)
{
	int i, j;

	if (!pdev)
		return;
	for (i = 0; i < MAX_IOMMU; i++)
		if (iommus[i].dev == &pdev->dev) {
			anota_mestre(i, mestre);
			return;
		}
	for (i = 0; i < MAX_IOMMU && iommus[i].dev; i++)
		;
	if (i == MAX_IOMMU)
		return;
	anota_mestre(i, mestre);
	for (j = 0; j < MAX_BASES; j++) {
		/*
		 * So mapeia (a regiao ja e do rk_iommu, nao da para reservar de
		 * novo). devm no dispositivo do IOMMU: some quando ele sair.
		 */
		struct resource *r = platform_get_resource(pdev, IORESOURCE_MEM, j);
		void __iomem *b;

		if (!r)
			break;
		b = devm_ioremap(&pdev->dev, r->start, resource_size(r));
		if (!b)
			break;
		iommus[i].base[j] = b;
	}
	iommus[i].n = j;
	iommus[i].dev = &pdev->dev;
}

#ifdef CONFIG_ARM_DMA_USE_IOMMU
/* Reserva os primeiros 64 KiB de IOVA para nunca entregar endereco 0 ao VPU. */
static void reserva_iova_zero(struct dma_iommu_mapping *m)
{
	unsigned long flags;
	int b;

	if (!m || !m->bitmaps || !m->bitmaps[0])
		return;
	spin_lock_irqsave(&m->lock, flags);
	if (m->base == 0) {
		for (b = 0; b < 16 && b < m->bits; b++)
			__set_bit(b, m->bitmaps[0]);
	}
	spin_unlock_irqrestore(&m->lock, flags);
}

static struct dma_iommu_mapping *prepara_mapping_compartilhado(struct device *dev)
{
	int idx = iommu_do_mestre(dev);
	struct iommu_group *grp = dev->iommu_group;
	struct dma_iommu_mapping *m;
	int k, ret;

	if (idx < 0 || !grp || !arm_iommu_dma_ops)
		return NULL;

	if (!iommus[idx].shared_map) {
		m = arm_iommu_create_mapping(dev, 0, SZ_2G);
		if (IS_ERR_OR_NULL(m)) {
			dev_err(dev, "rkmppw: arm_iommu_create_mapping failed (%ld)\n",
				PTR_ERR(m));
			return NULL;
		}
		reserva_iova_zero(m);
		ret = iommu_attach_group(m->domain, grp);
		if (ret) {
			dev_err(dev, "rkmppw: iommu_attach_group failed (%d)\n", ret);
			arm_iommu_release_mapping(m);
			return NULL;
		}
		iommus[idx].shared_map = m;
		iommus[idx].shared_group = grp;
		iommus[idx].shared_refs = 0;
	}

	m = iommus[idx].shared_map;
	for (k = 0; k < MAX_MESTRES; k++) {
		if (!iommus[idx].shared_mestre[k]) {
			iommus[idx].shared_mestre[k] = dev;
			iommus[idx].orig_dma_ops[k] = get_dma_ops(dev);
			iommus[idx].shared_refs++;
			break;
		}
	}
	to_dma_iommu_mapping(dev) = m;
	set_dma_ops(dev, arm_iommu_dma_ops);
	/*
	 * O mapping e do grupo (vdpu+vepu), nao do dispositivo: sem isto, ao
	 * desligar o driver o arch_teardown_dma_ops do ARM faria
	 * arm_iommu_detach_device (WARN: grupo com 2 dispositivos) e liberaria o
	 * mapping ainda em uso pelo outro (WARN no rk_iommu_domain_free). Quem
	 * desmonta e o rkmppw_solta_grupo, quando o ultimo dispositivo sai.
	 */
	dev->archdata.dma_ops_setup = 0;
	return m;
}
#endif

struct iommu_domain *rkmppw_dominio(struct device *dev)
{
	struct iommu_domain *d;
#ifdef CONFIG_ARM_DMA_USE_IOMMU
	struct dma_iommu_mapping *m;
#else
	void *m = NULL;
#endif

	dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	dma_set_max_seg_size(dev, DMA_BIT_MASK(32));

#ifdef CONFIG_ARM_DMA_USE_IOMMU
	m = to_dma_iommu_mapping(dev);
	if (m) {
		if (!arm_iommu_dma_ops)
			arm_iommu_dma_ops = get_dma_ops(dev);
		reserva_iova_zero(m);
	} else {
		m = prepara_mapping_compartilhado(dev);
	}
#endif
	d = iommu_get_domain_for_dev(dev);
	dev_info(dev, "rkmppw: domain %px (type %#x cookie %d), ARM mapping %px, max_seg %#lx\n",
		 d, d ? d->type : 0, d ? (int)d->cookie_type : -1, m,
		 (unsigned long)dma_get_max_seg_size(dev));
	return m ? NULL : d;
}

void rkmppw_solta_grupo(struct iommu_group *group)
{
#ifdef CONFIG_ARM_DMA_USE_IOMMU
	int i, k;

	if (!group)
		return;
	for (i = 0; i < MAX_IOMMU; i++) {
		if (iommus[i].shared_group != group || !iommus[i].shared_map)
			continue;
		if (--iommus[i].shared_refs > 0)
			return;
		for (k = 0; k < MAX_MESTRES; k++) {
			struct device *mdev = iommus[i].shared_mestre[k];

			if (!mdev)
				continue;
			to_dma_iommu_mapping(mdev) = NULL;
			set_dma_ops(mdev, iommus[i].orig_dma_ops[k]);
			iommus[i].shared_mestre[k] = NULL;
			iommus[i].orig_dma_ops[k] = NULL;
		}
		iommu_detach_group(iommus[i].shared_map->domain, group);
		arm_iommu_release_mapping(iommus[i].shared_map);
		iommus[i].shared_map = NULL;
		iommus[i].shared_group = NULL;
		return;
	}
#endif
}

void rkmppw_sync_reuso(struct device *dev, struct sg_table *sgt, size_t size)
{
	if (dev && sgt && size && size <= SZ_1M)
		dma_sync_sgtable_for_device(dev, sgt, DMA_TO_DEVICE);
}

/* le o STATUS da base que esta em page fault naquele iova */
static u32 status_real(struct device *iommu_dev, unsigned long iova)
{
	int i, j;

	for (i = 0; i < MAX_IOMMU; i++) {
		if (iommus[i].dev != iommu_dev)
			continue;
		for (j = 0; j < iommus[i].n; j++) {
			u32 st = readl(iommus[i].base[j] + RK_MMU_STATUS);
			u32 fa = readl(iommus[i].base[j] + RK_MMU_PAGE_FAULT_ADDR);

			if ((st & RK_MMU_STATUS_PAGE_FAULT_ACTIVE) && fa == (u32)iova)
				return st;
		}
	}
	return 0;
}

static int trampolim(struct iommu_domain *domain, struct device *iommu_dev,
		     unsigned long iova, int flags, void *unused)
{
	iommu_fault_handler_t h = NULL;
	void *t = NULL;
	unsigned long f;
	int i;

	spin_lock_irqsave(&lock, f);
	for (i = 0; i < MAX_IOMMU; i++)
		if (fhs[i].domain == domain) {
			h = fhs[i].handler;
			t = fhs[i].token;
			break;
		}
	spin_unlock_irqrestore(&lock, f);

	if (!h)
		return -ENOSYS;
	return h(domain, iommu_dev, iova, status_real(iommu_dev, iova), t);
}

void rkmppw_set_fault_handler(struct iommu_domain *domain,
			      iommu_fault_handler_t handler, void *token)
{
	unsigned long f;
	int i, livre = -1;

	if (!domain)
		return;

	spin_lock_irqsave(&lock, f);
	for (i = 0; i < MAX_IOMMU; i++) {
		if (fhs[i].domain == domain)
			break;
		if (!fhs[i].domain && livre < 0)
			livre = i;
	}
	if (i == MAX_IOMMU && livre >= 0) {
		i = livre;
		fhs[i].domain = domain;
	}
	if (i < MAX_IOMMU) {
		fhs[i].handler = handler;
		fhs[i].token = token;
	}
	spin_unlock_irqrestore(&lock, f);

	/* o mainline so aceita em dominio sem cookie (o mapping legado do ARM) */
	if (domain->cookie_type == IOMMU_COOKIE_NONE)
		iommu_set_fault_handler(domain, trampolim, NULL);
	else if (!(domain->cookie_type == IOMMU_COOKIE_FAULT_HANDLER &&
		   domain->handler == trampolim))
		pr_warn_once("rkmppw: IOMMU domain without a fault handler (cookie %d)\n",
			     domain->cookie_type);
}

/*
 * API privada do IOMMU da Rockchip (soc/rockchip/rockchip_iommu.h, com
 * CONFIG_ROCKCHIP_IOMMU ligada) sobre o rk_iommu do mainline. O MPP chama
 * disable+enable depois de cada reset do decodificador (o reset do RKVDEC
 * derruba o NIU por onde passa o IOMMU): isso e o runtime suspend/resume do
 * rk_iommu, que no resume faz o force reset, regrava o DTE e liga o paging.
 */
#include <soc/rockchip/rockchip_iommu.h>

#define RK_MMU_STATUS_PAGING_ENABLED	BIT(0)

static int chama_pm(struct device *mestre, bool liga)
{
	int i = iommu_do_mestre(mestre);
	struct device *d;
	const struct dev_pm_ops *pm;

	if (i < 0)
		return -ENODEV;
	d = iommus[i].dev;
	if (!d->driver || !d->driver->pm)
		return -ENODEV;
	pm = d->driver->pm;
	if (liga)
		return pm->runtime_resume ? pm->runtime_resume(d) : 0;
	return pm->runtime_suspend ? pm->runtime_suspend(d) : 0;
}

int rockchip_iommu_disable(struct device *dev)
{
	return chama_pm(dev, false);
}
EXPORT_SYMBOL_GPL(rockchip_iommu_disable);

int rockchip_iommu_enable(struct device *dev)
{
	return chama_pm(dev, true);
}
EXPORT_SYMBOL_GPL(rockchip_iommu_enable);

int rockchip_iommu_force_reset(struct device *dev)
{
	return chama_pm(dev, true);
}

bool rockchip_iommu_is_enabled(struct device *dev)
{
	int i = iommu_do_mestre(dev);

	if (i < 0 || !iommus[i].n)
		return false;
	return readl(iommus[i].base[0] + RK_MMU_STATUS) & RK_MMU_STATUS_PAGING_ENABLED;
}

void __iomem *rockchip_get_iommu_base(struct device *master_dev, int idx)
{
	int i = iommu_do_mestre(master_dev);

	if (i < 0 || idx >= iommus[i].n)
		return NULL;
	return iommus[i].base[idx];
}

/* o rk_iommu do mainline ja faz o PAGE_FAULT_DONE e trata a IRQ */
int rockchip_pagefault_done(struct device *master_dev) { return 0; }
void rockchip_iommu_mask_irq(struct device *dev) { }
void rockchip_iommu_unmask_irq(struct device *dev) { }
