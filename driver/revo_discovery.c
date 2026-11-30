// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - topology providers.
 *
 * A provider answers one question: which block devices belong to which card,
 * and on which port. Members are found through device parentage only; there
 * are no /dev/sdX names, host numbers, BARs or capacities in here.
 *
 * pci:        whitelisted OCZ cards (the unmodified mvsas driver owns them)
 * scsi host:  test provider, one SCSI host (scsi_debug) plays a card
 * manual:     test provider, explicit list (null_blk, loop)
 */
#include <linux/blkdev.h>
#include <linux/device.h>
#include <linux/pci.h>
#include <linux/string.h>
#include <scsi/scsi_device.h>
#include <scsi/scsi_host.h>
#include <scsi/scsi_transport_sas.h>

#include "revo.h"

struct revo_walk {
	struct revo_topology	*topo;
	struct device		*root;
};

/* block_class and disk_type are not exported; their names are stable ABI. */
static bool revo_dev_is_disk(const struct device *dev)
{
	return dev->class && !strcmp(dev->class->name, "block") &&
	       dev->type && dev->type->name &&
	       !strcmp(dev->type->name, "disk");
}

static void revo_topo_add(struct revo_walk *w, struct device *disk_dev)
{
	struct revo_topology *topo = w->topo;
	struct scsi_device *sdev = NULL;
	bool have_phy = false;
	struct device *p;
	u32 port = 0;

	for (p = disk_dev->parent; p; p = p->parent) {
		if (!sdev && scsi_is_sdev_device(p))
			sdev = to_scsi_device(p);
		if (!have_phy && scsi_is_sas_rphy(p)) {
			port = dev_to_rphy(p)->identify.phy_identifier;
			have_phy = true;
		}
		if (p == w->root)
			break;
	}

	if (!sdev) {
		topo->ambiguous = "a member is not a SCSI disk";
	} else {
		if (sdev->lun)
			topo->ambiguous = "a member has a LUN other than 0";
		/* Stable PHY number where the transport has one. */
		if (!have_phy)
			port = (sdev->channel << 16) | sdev->id;
	}

	if (topo->nr < REVO_MAX_MEMBERS) {
		topo->cand[topo->nr].devt = disk_dev->devt;
		topo->cand[topo->nr].port = port;
	}
	topo->nr++;
}

static int revo_walk_cb(struct device *dev, void *data)
{
	if (revo_dev_is_disk(dev)) {
		revo_topo_add(data, dev);
		return 0;	/* partitions are not members */
	}
	return device_for_each_child(dev, data, revo_walk_cb);
}

/* Order by port and reject two members on one port. */
static void revo_topo_finish(struct revo_topology *topo)
{
	unsigned int n = min_t(unsigned int, topo->nr, REVO_MAX_MEMBERS);
	unsigned int i, j;

	for (i = 1; i < n; i++) {
		struct revo_candidate c = topo->cand[i];

		for (j = i; j > 0 && topo->cand[j - 1].port > c.port; j--)
			topo->cand[j] = topo->cand[j - 1];
		topo->cand[j] = c;
	}
	for (i = 1; i < n; i++)
		if (topo->cand[i].port == topo->cand[i - 1].port ||
		    topo->cand[i].devt == topo->cand[i - 1].devt)
			topo->ambiguous = "two members on the same port";
}

static void revo_walk(struct device *root, struct revo_topology *topo)
{
	struct revo_walk w = { .topo = topo, .root = root };

	device_for_each_child(root, &w, revo_walk_cb);
	revo_topo_finish(topo);
}

#ifdef CONFIG_PCI
/*
 * Confirmed models only. driver_data is the number of SSD members on the
 * card. Other OCZ IDs known to mvsas are candidates, not supported models.
 */
static const struct pci_device_id revo_pci_ids[] = {
	{ PCI_DEVICE(0x1b85, 0x1041), .driver_data = 4 }, /* RevoDrive 3 X2 */
	{ }
};
#endif

/* One topology per whitelisted PCI function, in bus order. */
int revo_discover_pci(struct revo_topology *topos, unsigned int max)
{
	unsigned int nr = 0;
#ifdef CONFIG_PCI
	struct pci_dev *pdev = NULL;

	for_each_pci_dev(pdev) {
		const struct pci_device_id *id;
		struct revo_topology *topo;

		id = pci_match_id(revo_pci_ids, pdev);
		if (!id)
			continue;
		if (nr == max) {
			pr_warn("openrevo: more than %u cards, ignoring %s\n",
				max, pci_name(pdev));
			continue;
		}
		topo = &topos[nr++];
		memset(topo, 0, sizeof(*topo));
		snprintf(topo->id, sizeof(topo->id), "pci-%s", pci_name(pdev));
		topo->expected = id->driver_data;
		topo->pci = true;
		revo_walk(&pdev->dev, topo);
	}
#endif
	return nr;
}

int revo_discover_scsi_host(unsigned int hostno, unsigned int expected,
			    struct revo_topology *topo)
{
	struct Scsi_Host *shost = scsi_host_lookup(hostno);

	if (IS_ERR_OR_NULL(shost))
		return -ENODEV;

	memset(topo, 0, sizeof(*topo));
	snprintf(topo->id, sizeof(topo->id), "scsi-host%u", hostno);
	topo->expected = expected;
	revo_walk(&shost->shost_gendev, topo);
	scsi_host_put(shost);
	return 0;
}

int revo_discover_manual(char *paths, struct revo_topology *topo)
{
	char *path;
	int ret;

	memset(topo, 0, sizeof(*topo));
	while ((path = strsep(&paths, " ,\n")) != NULL) {
		dev_t devt;

		if (!*path)
			continue;
		ret = lookup_bdev(path, &devt);
		if (ret)
			return ret;
		if (topo->nr < REVO_MAX_MEMBERS) {
			topo->cand[topo->nr].devt = devt;
			topo->cand[topo->nr].port = topo->nr;
		}
		topo->nr++;
	}
	if (!topo->nr)
		return -EINVAL;
	snprintf(topo->id, sizeof(topo->id), "manual-%u:%u",
		 MAJOR(topo->cand[0].devt), MINOR(topo->cand[0].devt));
	revo_topo_finish(topo);
	return 0;
}

/* Does a card without a disk still describe what the provider sees now? */
bool revo_topology_matches(const struct revo_card *card,
			   const struct revo_topology *topo)
{
	unsigned int i, j;

	/* Topology problems may have gone away; always look again. */
	if (card->lock_class == REVO_LOCK_TOPOLOGY || topo->ambiguous)
		return false;
	if (topo->nr != card->nr_members)
		return false;
	for (i = 0; i < topo->nr; i++) {
		for (j = 0; j < card->nr_members; j++)
			if (card->members[j].devt == topo->cand[i].devt)
				break;
		if (j == card->nr_members)
			return false;
	}
	return true;
}
