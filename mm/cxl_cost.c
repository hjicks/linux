#include <linux/module.h>
#include <linux/kernel.h>
#include <linux/mm.h> /* page */
#include <linux/highmem.h> /* page_address/copy_highpage */
#include <linux/ktime.h> /* ktime_get_ns */
#include <linux/kthread.h> /* kthread_run */
#include <linux/numa.h>
#include <linux/delay.h> /* msleep */
#include <linux/err.h>

static int fast_node = 0;
static int slow_node = 1;
module_param(fast_node, int, 0444);
module_param(slow_node, int, 0444);

static u64 demotion_cost;
static u64 promotion_cost;
static u64 swap_cost;
static u64 fast_cost;
static u64 slow_cost;

static struct page *fast_data;
static struct page *slow_data;

static struct task_struct *task;
static unsigned int interval = 1000; /* in ms */
module_param(interval, uint, 0444);

/*
 * reads a page and returns time it took
 */
static u64 read_page_ns(struct page *page)
{
	unsigned long *p;
	u64 start;

	if (!page)
		return 0;
	p = page_address(page);
	start = ktime_get_ns();
	(void)READ_ONCE(*p);
	return ktime_get_ns() - start;
}

/*
 * move a page between nodes, returns the time it took (ns), 0 on failure
 */
static u64 move_around(struct page **pp, int dst_node)
{
	u64 start, end;
	struct page *tmp;
	struct page *src;

	if (!pp || !*pp)
		return 0;

	src = *pp;
	tmp = alloc_pages_node(dst_node, GFP_KERNEL, 0); /* where, flags, order 0 = 4k */
	if (!tmp)
		return 0;

	start = ktime_get_ns();
	copy_highpage(tmp, src);
	end = ktime_get_ns();

	*pp = tmp;

	return end - start;
}

/*
 * updates stats, main thread should call this
 */
static void update_stats(void)
{
	u64 promotion, demotion;

	fast_cost = read_page_ns(fast_data);
	slow_cost = read_page_ns(slow_data);

	promotion = move_around(&slow_data, fast_node);
	if (promotion)
		promotion_cost = promotion;

	demotion = move_around(&fast_data, slow_node);
	if (demotion)
		demotion_cost = demotion;

	swap_cost = promotion_cost + demotion_cost;
}

static int cxl_cost_stats_thread(void *unused)
{
	while (!kthread_should_stop()) {
	
	update_stats();
		pr_info_ratelimited("[cxl_cost2]: promotion: %llu, demotion: %llu, fast: %llu, slow: %llu\n",
				    promotion_cost, demotion_cost, fast_cost, slow_cost);
		msleep(interval ? interval : 1000);
	}
	return 0;
}

static int __init cxl_cost_stats_init(void)
{
	fast_data = alloc_pages_node(fast_node, GFP_KERNEL, 0);
	slow_data = alloc_pages_node(slow_node, GFP_KERNEL, 0);
	if (!fast_data || !slow_data)
		return -ENOMEM;

	task = kthread_run(cxl_cost_stats_thread, NULL, "cxl_cost_stats");
	if (IS_ERR(task))
		return PTR_ERR(task);
	return 0;
}

static void __exit cxl_cost_stats_exit(void)
{
	if (task && !IS_ERR(task))
		kthread_stop(task);
}

module_init(cxl_cost_stats_init);
module_exit(cxl_cost_stats_exit);
//MODULE_LICENSE("Proprietary"); // doesnt build
MODULE_LICENSE("GPL");
