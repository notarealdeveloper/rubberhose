// SPDX-License-Identifier: GPL-2.0-only

#include <linux/compiler.h>
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/kobject.h>
#include <linux/module.h>
#include <linux/string.h>
#include <linux/sysfs.h>

/*
 * Tablets VI–VII of ENUMAELISH, in the archive's spellings. Follow
 * Sophus Helle's numbering at VII 86–89: mummu describes ZULUMMAR
 * (Zulummu), name 34. GISHNUMUNAB is name 35.
 */
static const char *const marduk_names[] = {
	"MARDUK",
	"MARUKKA",
	"MARUTUKKU",
	"BARASHAKUSHU",
	"LUGALDIMMERANKIA",
	"NARI-LUGALDIMMERANKIA",
	"ASARULUDU",
	"NAMTILLAKU",
	"NAMRU",
	"ASARU",
	"ASARUALIM",
	"ASARUALIMNUNNA",
	"TUTU",
	"ZIUKKINNA",
	"ZIKU",
	"AGAKU",
	"TUKU",
	"SHAZU",
	"ZISI",
	"SUHRIM",
	"SUHGURIM",
	"ZAHRIM",
	"ZAHGURIM",
	"ENBILULU",
	"EPADUN",
	"ENBILULUGUGAL",
	"HEGAL",
	"SIRSIR",
	"MALAH",
	"GIL",
	"GILMA",
	"AGILMA",
	"ZULUM",
	"ZULUMMAR",
	"GISHNUMUNAB",
	"LUGALABDUBUR",
	"PAGALGUENNA",
	"LUGALDURMAH",
	"ARANUNNA",
	"DUMUDUKU",
	"LUGALLANNA",
	"LUGALUGGA",
	"IRKINGU",
	"KINMA",
	"ESIZKUR",
	"GIBIL",
	"ADDU",
	"ASHARU",
	"NEBIRU",
	"LORD OF THE LANDS",
};
static_assert(ARRAY_SIZE(marduk_names) == 50);

static struct kobject *rubberhose;
static unsigned int selected_name;

static ssize_t names_show(struct kobject *object, struct kobj_attribute *attr,
			  char *buf)
{
	int length = 0;
	unsigned int i;

	for (i = 0; i < ARRAY_SIZE(marduk_names); i++)
		length += sysfs_emit_at(buf, length, "%s\n", marduk_names[i]);

	return length;
}

static ssize_t name_show(struct kobject *object, struct kobj_attribute *attr,
			 char *buf)
{
	return sysfs_emit(buf, "%s\n", marduk_names[READ_ONCE(selected_name)]);
}

static ssize_t name_store(struct kobject *object, struct kobj_attribute *attr,
			  const char *buf, size_t count)
{
	size_t length = count;
	unsigned int i;

	if (length && buf[length - 1] == '\n')
		length--;

	for (i = 0; i < ARRAY_SIZE(marduk_names); i++) {
		if (length == strlen(marduk_names[i]) &&
		    memcmp(buf, marduk_names[i], length) == 0) {
			WRITE_ONCE(selected_name, i);
			return count;
		}
	}

	return -EINVAL;
}

static ssize_t timeout_seconds_show(struct kobject *object,
				    struct kobj_attribute *attr, char *buf)
{
	return sysfs_emit(buf, "%zu\n",
			  strlen(marduk_names[READ_ONCE(selected_name)]));
}

static struct kobj_attribute names_attr = __ATTR_RO(names);
static struct kobj_attribute name_attr = __ATTR_RW(name);
static struct kobj_attribute timeout_seconds_attr = __ATTR_RO(timeout_seconds);

static struct attribute *rubberhose_attrs[] = {
	&names_attr.attr,
	&name_attr.attr,
	&timeout_seconds_attr.attr,
	NULL,
};

static const struct attribute_group rubberhose_attr_group = {
	.attrs = rubberhose_attrs,
};

static int __init rubberhose_init(void)
{
	int error;

	rubberhose = kobject_create_and_add("rubberhose", kernel_kobj);
	if (!rubberhose)
		return -ENOMEM;

	error = sysfs_create_group(rubberhose, &rubberhose_attr_group);
	if (error)
		kobject_put(rubberhose);

	return error;
}

static void __exit rubberhose_exit(void)
{
	sysfs_remove_group(rubberhose, &rubberhose_attr_group);
	kobject_put(rubberhose);
}

module_init(rubberhose_init);
module_exit(rubberhose_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Rubberhose kernel control interface");
