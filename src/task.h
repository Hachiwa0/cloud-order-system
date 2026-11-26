/* task.h —— 后台定时任务
 * 设计: 不用独立线程 —— 主循环 select 空闲超时时调用 task_tick(),
 * 从而保证 fork 出的子进程永远不会继承"线程持有的锁"(fork 死锁隐患)。 */
#ifndef TASK_H
#define TASK_H

void task_tick(void);      /* 主循环每次空闲/每连接后调用, 内部自带 30 秒节流 */

#endif
