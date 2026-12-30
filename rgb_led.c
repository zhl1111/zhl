/*
 * RGB三色灯驱动适配层（静默版）
 * 运行全程不打印日志，避免串口刷屏
 */
#include "common.h"

/* RGB灯设备文件描述符；初始-1表示尚未找到或尚未打开可用设备。 */
static int led_fd = -1;
/* 初始化失败警告只打印一次，避免重复初始化时持续刷屏。 */
static int init_warned = 0;

int rgb_led_init(void)
{
    /* 按优先顺序尝试旧设备节点和新设备节点；数组末尾NULL表示遍历结束。 */
    const char *paths[] = {"/dev/led", "/dev/newled", NULL};
    for(int i = 0; paths[i]; i++) {
        /* 某一路径成功打开后立即保留描述符并跳出循环。 */
        led_fd = open(paths[i], O_RDWR);
        if(led_fd >= 0) break;
    }

    /* 两个设备节点均不可用时进入模拟模式；调用方仍可能继续运行但灯操作为空。 */
    if(led_fd < 0) {
        /* 首次失败打印警告，后续失败仅更新失败状态，不重复输出日志。 */
        if(!init_warned) {
            printf("⚠️  RGB灯设备未找到，进入模拟模式\n");
            init_warned = 1;
        }
        return -1;
    }

    /* 设备就绪后先逐个熄灭三色，确保初始化后不会因上电残留状态而误亮。 */
    int color;
    color = RED_LED;   ioctl(led_fd, LED_OFF, &color);
    color = GREEN_LED; ioctl(led_fd, LED_OFF, &color);
    color = BLUE_LED;  ioctl(led_fd, LED_OFF, &color);
    return 0;
}

void rgb_led_set(int r, int g, int b)
{
    /* 未找到有效设备时模拟模式下直接忽略颜色设置，不访问无效描述符。 */
    if(led_fd < 0) return;
    /* color保存当前要控制的颜色编号，作为ioctl的参数传给驱动。 */
    int color;

    /* r为真时点亮红灯，否则熄灭红灯；状态由调用方传入的开关值决定。 */
    if(r) { color = RED_LED;   ioctl(led_fd, LED_ON,  &color); }
    else  { color = RED_LED;   ioctl(led_fd, LED_OFF, &color); }

    /* g为真时点亮绿灯，否则熄灭绿灯，独立更新绿灯通道。 */
    if(g) { color = GREEN_LED; ioctl(led_fd, LED_ON,  &color); }
    else  { color = GREEN_LED; ioctl(led_fd, LED_OFF, &color); }

    /* b为真时点亮蓝灯，否则熄灭蓝灯，独立更新蓝灯通道。 */
    if(b) { color = BLUE_LED;  ioctl(led_fd, LED_ON,  &color); }
    else  { color = BLUE_LED;  ioctl(led_fd, LED_OFF, &color); }
}

void rgb_led_deinit(void)
{
    /* 仅在设备有效时执行释放：先熄灭各通道，再关闭文件并清空描述符。 */
    if(led_fd >= 0) {
        int color;
        color = RED_LED;   ioctl(led_fd, LED_OFF, &color);
        color = GREEN_LED; ioctl(led_fd, LED_OFF, &color);
        color = BLUE_LED;  ioctl(led_fd, LED_OFF, &color);
        close(led_fd);
        led_fd = -1;
    }
}
