// SPDX-License-Identifier: GPL-2.0-only
/* Primary VM camera subset of the Qualcomm Android mem-buf UAPI. */
#include <linux/cdev.h>
#include <linux/compat.h>
#include <linux/device.h>
#include <linux/dma-buf.h>
#include <linux/file.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/slab.h>
#include "canoe-membuf.h"
#include "canoe-membuf-abi.h"

enum vm_slot { TRUSTED_VM, OEM_VM, CAMERA_VM, CDSP_VM, EVA_VM, PREVIEW_VM, NR_VMS };
static const char * const names[NR_VMS] = {
	"qcom,trusted_vm", "qcom,oemvm", "qcom,cp_camera", "qcom,cp_cdsp", "qcom,cp_non_pixel",
	"qcom,cp_camera_preview",
};
static u16 vmids[NR_VMS];
static struct cdev vm_cdev;
static dev_t first_vm;

static char *vm_devnode(const struct device *dev, umode_t *mode)
{
	return kasprintf(GFP_KERNEL, "mem_buf_vm/%s", dev_name(dev));
}

static const struct class vm_class = { .name = "mem_buf_vm", .devnode = vm_devnode };

static int vm_open(struct inode *inode, struct file *file)
{
	unsigned int n = iminor(inode) - MINOR(first_vm);

	if (n >= NR_VMS || !vmids[n])
		return -ENODEV;
	file->private_data = (void *)(unsigned long)vmids[n];
	return 0;
}

static const struct file_operations vm_fops = {
	.owner = THIS_MODULE, .open = vm_open, .llseek = noop_llseek,
};

static int vm_from_fd(unsigned int n)
{
	struct file *f = fget(n);
	int vmid;

	if (!f)
		return -EBADF;
	vmid = f->f_op == &vm_fops ? (int)(unsigned long)f->private_data : -EINVAL;
	fput(f);
	return vmid;
}

/* Only firmware-defined camera ACLs are accepted; input order is immaterial. */
static int camera_region_for_acl(u16 *ids, unsigned int count, u16 trusted, u16 oem)
{
	if (!count || count > 2)
		return -EINVAL;
	if (count == 2 && (ids[1] == trusted || ids[1] == CANOE_VMID_CP_CAMERA))
		swap(ids[0], ids[1]);
	if (trusted && ids[0] == trusted &&
	    (count == 1 || (oem && ids[1] == oem)))
		return QCOM_CAM_TRUSTED;
	if (ids[0] == CANOE_VMID_CP_CAMERA) {
		if (count == 1)
			return QCOM_CAM_LEGACY;
		if (ids[1] == CANOE_VMID_CP_CAMERA_PREVIEW)
			return QCOM_CAM_PREVIEW;
		if (ids[1] == CANOE_VMID_CP_CDSP)
			return QCOM_CAM_CDSP;
	}
	if (count == 1 && ids[0] == CANOE_VMID_CP_CAMERA_PREVIEW)
		return QCOM_CAM_PREVIEW;
	if (count == 1 && ids[0] == CANOE_VMID_CP_NON_PIXEL)
		return QCOM_CAM_EVA;
	return -EACCES;
}

static int membuf_lend(struct mem_buf_lend_ioctl_arg *arg)
{
	struct acl_entry acl[2];
	struct dma_buf *buf;
	u16 ids[ARRAY_SIZE(acl)];
	u32 handle;
	int region, ret;
	unsigned int i;

	if (arg->reserved0 || arg->reserved1 || arg->reserved2 ||
	    !arg->nr_acl_entries || arg->nr_acl_entries > ARRAY_SIZE(acl))
		return -EINVAL;
	if (copy_from_user(acl, u64_to_user_ptr(arg->acl_list), arg->nr_acl_entries * sizeof(acl[0])))
		return -EFAULT;
	for (i = 0; i < arg->nr_acl_entries; i++) {
		ret = vm_from_fd(acl[i].vmid);
		if (ret < 0)
			return ret;
		ids[i] = ret;
		if (acl[i].perms != (ret == CANOE_VMID_CP_CAMERA_PREVIEW ? MEM_BUF_PERM_FLAG_READ :
					    MEM_BUF_PERM_FLAG_READ | MEM_BUF_PERM_FLAG_WRITE))
			return -EACCES;
	}
	region = camera_region_for_acl(ids, arg->nr_acl_entries, vmids[TRUSTED_VM], vmids[OEM_VM]);
	if (region < 0)
		return region;
	buf = dma_buf_get(arg->dma_buf_fd);
	if (IS_ERR(buf))
		return PTR_ERR(buf);
	ret = canoe_camera_lend_fd(buf, region, ids, arg->nr_acl_entries, &handle);
	dma_buf_put(buf);
	if (!ret)
		arg->memparcel_hdl = handle;
	return ret;
}

static int camera_exclusive(struct dma_buf **backing, struct dma_buf **secure, void *data)
{
	*(u32 *)data = !*secure;
	return 0;
}

static long membuf_ioctl(struct file *file, unsigned int cmd, unsigned long user)
{
	union {
		struct mem_buf_lend_ioctl_arg lend;
		struct mem_buf_reclaim_ioctl_arg reclaim;
		struct mem_buf_exclusive_owner_ioctl_arg owner;
		struct mem_buf_get_memparcel_hdl_ioctl_arg get;
	} arg;
	struct dma_buf *buf;
	void __user *ptr = (void __user *)user;
	u32 fd, handle;
	int ret;

	switch (cmd) {
	case MEM_BUF_IOC_LEND:
	case MEM_BUF_IOC_RECLAIM:
	case MEM_BUF_IOC_EXCLUSIVE_OWNER:
	case MEM_BUF_IOC_GET_MEMPARCEL_HDL:
		break;
	default:
		return -ENOTTY;
	}
	if (copy_from_user(&arg, ptr, _IOC_SIZE(cmd)))
		return -EFAULT;
	if (cmd == MEM_BUF_IOC_LEND) {
		ret = membuf_lend(&arg.lend);
	} else {
		if (cmd == MEM_BUF_IOC_RECLAIM) {
			if (arg.reclaim.reserved0 || arg.reclaim.reserved1 || arg.reclaim.reserved2)
				return -EINVAL;
			fd = arg.reclaim.dma_buf_fd;
		} else if (cmd == MEM_BUF_IOC_EXCLUSIVE_OWNER) {
			fd = arg.owner.dma_buf_fd;
		} else {
			fd = arg.get.dma_buf_fd;
		}
		buf = dma_buf_get(fd);
		if (IS_ERR(buf))
			return PTR_ERR(buf);
		switch (cmd) {
		case MEM_BUF_IOC_RECLAIM:
			ret = canoe_camera_return_fd(buf);
			break;
		case MEM_BUF_IOC_EXCLUSIVE_OWNER:
			ret = qcom_camera_heap_transaction(buf, QCOM_HEAP_QUERY, camera_exclusive,
							   &arg.owner.is_exclusive_owner);
			break;
		default:
			ret = canoe_camera_fd_handle(buf, &handle);
			if (!ret)
				arg.get.memparcel_hdl = handle;
		}
		dma_buf_put(buf);
	}
	if (ret)
		return ret;
	return copy_to_user(ptr, &arg, _IOC_SIZE(cmd)) ? -EFAULT : 0;
}

static const struct file_operations membuf_fops = {
	.owner = THIS_MODULE, .unlocked_ioctl = membuf_ioctl, .compat_ioctl = compat_ptr_ioctl,
};
static struct miscdevice membuf = {
	.minor = MISC_DYNAMIC_MINOR, .name = "membuf", .fops = &membuf_fops,
};

int canoe_membuf_register(struct device *parent, u16 tvm, u16 oem)
{
	struct device_node *np;
	unsigned int i;
	u32 primary;
	int ret;

	np = of_find_compatible_node(NULL, NULL, "qcom,mem-buf");
	if (!np)
		return -ENODEV;
	ret = of_device_is_available(np) && !of_property_read_u32(np, "qcom,vmid", &primary) &&
		primary == 3 && of_property_match_string(np, "qcom,mem-buf-capabilities", "supplier") >= 0 ?
		0 : -ENODEV;
	of_node_put(np);
	if (ret)
		return ret;
	vmids[TRUSTED_VM] = tvm;
	vmids[OEM_VM] = oem;
	vmids[CAMERA_VM] = CANOE_VMID_CP_CAMERA;
	vmids[CDSP_VM] = CANOE_VMID_CP_CDSP;
	vmids[PREVIEW_VM] = CANOE_VMID_CP_CAMERA_PREVIEW;
	vmids[EVA_VM] = CANOE_VMID_CP_NON_PIXEL;
	ret = alloc_chrdev_region(&first_vm, 0, NR_VMS, vm_class.name);
	if (ret)
		return ret;
	ret = class_register(&vm_class);
	if (ret)
		goto release_numbers;
	cdev_init(&vm_cdev, &vm_fops);
	vm_cdev.owner = THIS_MODULE;
	ret = cdev_add(&vm_cdev, first_vm, NR_VMS);
	if (ret)
		goto release_class;
	for (i = 0; i < NR_VMS; i++) {
		struct device *d;

		if (!vmids[i])
			continue;
		d = device_create(&vm_class, parent, first_vm + i, NULL, "%s", names[i]);
		if (IS_ERR(d)) {
			ret = PTR_ERR(d);
			goto release_nodes;
		}
	}
	membuf.parent = parent;
	ret = misc_register(&membuf);
	if (!ret)
		return 0;
release_nodes:
	while (i--)
		if (vmids[i])
			device_destroy(&vm_class, first_vm + i);
	cdev_del(&vm_cdev);
release_class:
	class_unregister(&vm_class);
release_numbers:
	unregister_chrdev_region(first_vm, NR_VMS);
	return ret;
}

void canoe_membuf_unregister(void)
{
	unsigned int i;

	misc_deregister(&membuf);
	for (i = 0; i < NR_VMS; i++)
		if (vmids[i])
			device_destroy(&vm_class, first_vm + i);
	cdev_del(&vm_cdev);
	class_unregister(&vm_class);
	unregister_chrdev_region(first_vm, NR_VMS);
}
