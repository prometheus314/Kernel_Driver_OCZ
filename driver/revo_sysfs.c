// SPDX-License-Identifier: GPL-2.0-only
/*
 * Copyright (C) 2026 Melowsyne Unipessoal Lda
 *
 * OpenRevo - status and control in /sys/class/openrevo/revoN/.
 */
#include <linux/device.h>
#include <linux/slab.h>
#include <linux/string.h>
#include <linux/sysfs.h>

#include "revo.h"

#define REVO_CONFIRM_BLANK	"ERASE"
#define REVO_CONFIRM_FOREIGN	"ERASE-FOREIGN-METADATA"
#define REVO_CONFIRM_METADATA	"ERASE-INCONSISTENT-METADATA"

static bool revo_card_has_layout(const struct revo_card *card)
{
	return card->state == REVO_READ_ONLY || card->state == REVO_ACTIVE;
}

static ssize_t state_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);

	return sysfs_emit(buf, "%s\n", revo_state_str(READ_ONCE(card->state)));
}
static DEVICE_ATTR_RO(state);

static ssize_t reason_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);
	ssize_t len;

	mutex_lock(&revo_mutex);
	len = sysfs_emit(buf, "%s\n", card->reason);
	mutex_unlock(&revo_mutex);
	return len;
}
static DEVICE_ATTR_RO(reason);

static ssize_t topology_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);

	return sysfs_emit(buf, "%s\n", card->topo_id);
}
static DEVICE_ATTR_RO(topology);

static ssize_t expected_members_show(struct device *dev,
				     struct device_attribute *attr, char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);

	return sysfs_emit(buf, "%u\n", card->expected);
}
static DEVICE_ATTR_RO(expected_members);

/* One line per member: index port device sectors primary backup foreign */
static ssize_t members_show(struct device *dev, struct device_attribute *attr,
			    char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);
	ssize_t len = 0;
	unsigned int i;

	mutex_lock(&revo_mutex);
	for (i = 0; i < card->nr_members; i++) {
		const struct revo_member *m = &card->members[i];

		if (!m->bdev)
			continue;
		len += sysfs_emit_at(buf, len, "%u %u %pg %llu %s %s %s\n", i,
				     m->port, m->bdev,
				     (unsigned long long)m->dev_sectors,
				     revo_sb_status_str(m->st_primary),
				     revo_sb_status_str(m->st_backup),
				     m->foreign ? "foreign" : "-");
	}
	mutex_unlock(&revo_mutex);
	return len;
}
static DEVICE_ATTR_RO(members);

static ssize_t chunk_sectors_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);
	ssize_t len;

	mutex_lock(&revo_mutex);
	len = sysfs_emit(buf, "%u\n", revo_card_has_layout(card) ?
			 card->geo.chunk_sectors : 0);
	mutex_unlock(&revo_mutex);
	return len;
}
static DEVICE_ATTR_RO(chunk_sectors);

static ssize_t array_sectors_show(struct device *dev,
				  struct device_attribute *attr, char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);
	ssize_t len;

	mutex_lock(&revo_mutex);
	len = sysfs_emit(buf, "%llu\n", revo_card_has_layout(card) ?
			 (unsigned long long)card->geo.array_sectors : 0ULL);
	mutex_unlock(&revo_mutex);
	return len;
}
static DEVICE_ATTR_RO(array_sectors);

static ssize_t array_uuid_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);
	ssize_t len;

	mutex_lock(&revo_mutex);
	if (revo_card_has_layout(card))
		len = sysfs_emit(buf, "%pUb\n", card->members[0].sb.array_uuid);
	else
		len = sysfs_emit(buf, "\n");
	mutex_unlock(&revo_mutex);
	return len;
}
static DEVICE_ATTR_RO(array_uuid);

static ssize_t generation_show(struct device *dev,
			       struct device_attribute *attr, char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);
	ssize_t len;

	mutex_lock(&revo_mutex);
	len = sysfs_emit(buf, "%llu\n", revo_card_has_layout(card) ?
			 (unsigned long long)card->members[0].sb.generation :
			 0ULL);
	mutex_unlock(&revo_mutex);
	return len;
}
static DEVICE_ATTR_RO(generation);

static ssize_t stats_show(struct device *dev, struct device_attribute *attr,
			  char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);

	return sysfs_emit(buf,
			  "flush %lld\npreflush_data %lld\nsplit_fallback %lld\nrejected %lld\n",
			  (long long)atomic64_read(&card->stat_flush),
			  (long long)atomic64_read(&card->stat_preflush_data),
			  (long long)atomic64_read(&card->stat_split_fallback),
			  (long long)atomic64_read(&card->stat_rejected));
}
static DEVICE_ATTR_RO(stats);

static ssize_t writable_show(struct device *dev, struct device_attribute *attr,
			     char *buf)
{
	struct revo_card *card = dev_to_revo_card(dev);

	return sysfs_emit(buf, "%d\n", READ_ONCE(card->writable));
}

static ssize_t writable_store(struct device *dev,
			      struct device_attribute *attr, const char *buf,
			      size_t count)
{
	struct revo_card *card = dev_to_revo_card(dev);
	bool writable;
	int ret;

	ret = kstrtobool(buf, &writable);
	if (ret)
		return ret;

	mutex_lock(&revo_mutex);
	ret = revo_card_set_writable(card, writable);
	mutex_unlock(&revo_mutex);
	return ret ? ret : count;
}
static DEVICE_ATTR_RW(writable);

/*
 * "confirm=<word> [chunk_kib=<n>]"
 *
 * A blank, complete card (VALIDATED) needs confirm=ERASE, or
 * confirm=ERASE-FOREIGN-METADATA if the metadata locations hold somebody
 * else's data (an md superblock sits at exactly 4 KiB). A card locked
 * because of untrustworthy OpenRevo metadata needs the longer word. A card
 * locked because of its topology cannot be initialised at all.
 */
static ssize_t initialize_store(struct device *dev,
				struct device_attribute *attr,
				const char *buf, size_t count)
{
	struct revo_card *card = dev_to_revo_card(dev);
	unsigned int chunk_kib = REVO_CHUNK_SECTORS_DEFAULT >> 1;
	const char *confirm = NULL, *need;
	char *copy, *cur, *tok;
	int ret = 0;

	copy = kstrndup(buf, count, GFP_KERNEL);
	if (!copy)
		return -ENOMEM;

	cur = copy;
	while ((tok = strsep(&cur, " \t\n")) != NULL) {
		if (!*tok)
			continue;
		if (!strncmp(tok, "confirm=", 8))
			confirm = tok + 8;
		else if (!strncmp(tok, "chunk_kib=", 10))
			ret = kstrtouint(tok + 10, 10, &chunk_kib);
		else
			ret = -EINVAL;
		if (ret)
			goto out;
	}
	if (chunk_kib > (REVO_CHUNK_SECTORS_MAX >> 1)) {
		ret = -EINVAL;
		goto out;
	}

	mutex_lock(&revo_mutex);
	if (card->state == REVO_VALIDATED)
		need = card->foreign ? REVO_CONFIRM_FOREIGN :
				       REVO_CONFIRM_BLANK;
	else if (card->state == REVO_LOCKED &&
		 card->lock_class == REVO_LOCK_METADATA)
		need = REVO_CONFIRM_METADATA;
	else
		need = NULL;

	if (!need)
		ret = -EINVAL;
	else if (!confirm || strcmp(confirm, need))
		ret = -EPERM;
	else
		ret = revo_card_initialize(card, chunk_kib << 1);
	mutex_unlock(&revo_mutex);
out:
	kfree(copy);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(initialize);

static struct attribute *revo_card_attrs[] = {
	&dev_attr_state.attr,
	&dev_attr_reason.attr,
	&dev_attr_topology.attr,
	&dev_attr_expected_members.attr,
	&dev_attr_members.attr,
	&dev_attr_chunk_sectors.attr,
	&dev_attr_array_sectors.attr,
	&dev_attr_array_uuid.attr,
	&dev_attr_generation.attr,
	&dev_attr_stats.attr,
	&dev_attr_writable.attr,
	&dev_attr_initialize.attr,
	NULL,
};

static const struct attribute_group revo_card_group = {
	.attrs = revo_card_attrs,
};

const struct attribute_group *revo_card_groups[] = {
	&revo_card_group,
	NULL,
};
