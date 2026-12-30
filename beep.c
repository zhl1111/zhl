/*
 * PWM蜂鸣器适配层
 * 采用“按需开关设备”策略：
 * 开启时打开设备并输出PWM，关闭时关闭设备文件，引脚切回GPIO模式，彻底停止异响
 */
#include "common.h"

/* 设备文件描述符：初始-1表示尚未打开；只有在蜂鸣器启用且确需发声时才打开。 */
static int beep_fd = -1;
/* 模块启用状态：初始化后为1，释放时为0；为0时所有开关操作直接忽略。 */
static int beep_en = 0;

/*
 * 蜂鸣器初始化
 * 初始化时不打开设备，保持待机状态，避免上电误响
 */
int beep_init(void)
{
    /* 仅设置启用状态，不立即打开设备，避免初始化阶段因设备默认状态产生误响。 */
    beep_en = 1;
    /* 提示初始化完成的待机状态；不改变任何设备或PWM寄存器。 */
    printf("✅PWM蜂鸣器初始化完成（待机状态）\n");
    return 0;
}

/*
 * 开启蜂鸣器
 */
void beep_on(void)
{
    /* 模块未启用时直接返回，防止反初始化后再次打开或控制设备。 */
    if(!beep_en) return;
    /* 首次发声时按需打开设备；已有有效描述符时复用，避免重复打开。 */
    if(beep_fd < 0) {
        beep_fd = open("/dev/pwm", O_RDWR);
        if(beep_fd < 0) {
            /* 打开失败时输出系统错误并保持待机状态，不继续发送后续ioctl。 */
            perror("open /dev/pwm failed");
            return;
        }
    }
    /* 300为PWM计数值，决定蜂鸣器驱动频率；仅在设备已成功打开后设置。 */
    int cnt = 300;
    /* 先配置计数值，再通过PWM_ON命令启动输出。 */
    ioctl(beep_fd, SET_CNT, &cnt);
    ioctl(beep_fd, PWM_ON);
}

/*
 * 关闭蜂鸣器
 * 关闭设备文件，引脚切回GPIO模式，彻底停止输出
 */
void beep_off(void)
{
    /* 未启用时不执行关闭，避免重复操作已释放或无效资源。 */
    if(!beep_en) return;
    /* 仅当描述符有效时发送关闭命令并释放设备文件。 */
    if(beep_fd >= 0) {
        /* 先停止PWM输出，再关闭文件，确保不会残留持续驱动。 */
        ioctl(beep_fd, PWM_OFF);
        close(beep_fd);
        /* 立即重置为-1，表示资源已释放且后续调用可重新按需打开。 */
        beep_fd = -1;
    }
}

/*
 * 蜂鸣器资源释放
 */
void beep_deinit(void)
{
    /* 先执行关闭流程，停止PWM并释放文件描述符。 */
    beep_off();
    /* 最后禁用模块，防止释放后继续发声或再次打开设备。 */
    beep_en = 0;
}
