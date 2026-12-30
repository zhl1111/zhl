/*
 * 键盘数码管初始化适配层
 * zlg72128_j_new 驱动支持 DISP_RESET 和 DISP_STR
 */
#include "common.h"

/*
 * 键盘数码管初始化
 * kfd 和 dfd 分别用于向调用方返回键盘及数码管设备描述符。
 * 返回值：0成功，-1失败。初始化失败时应由调用方根据输出句柄决定是否释放资源。
 */
int key_disp_init(int *key_fd, int *disp_fd)
{
    /* 键盘使用只读方式打开，后续由上层读取输入事件。 */
    int kfd = open("/dev/input/event4", O_RDONLY);
    /* 数码管需要读写控制接口；节点名依实际驱动和设备树配置而定。 */
    int dfd = open("/dev/zlg72128-0", O_RDWR);

    /* 键盘节点打开失败时，数码管尚未被赋给调用方，不在此处重复关闭。 */
    if(kfd < 0) {
        perror("打开键盘设备失败");
        return -1;
    }
    /* 数码管节点打开失败时保留已打开的键盘句柄供调用方清理，并明确数码管句柄无效。 */
    if(dfd < 0) {
        perror("打开数码管设备失败（请确认数码管驱动已加载）");
        *key_fd = kfd;
        *disp_fd = -1;
        return -1;
    }

    /* 两个设备都成功打开后，才把有效句柄输出给调用方。 */
    *key_fd = kfd;
    *disp_fd = dfd;

    /* test_buf 首字节为驱动约定的显示长度，其余元素依次写入数字 8 段码。
     * 数组实际使用的 9 个元素对应长度字节加 8 位显示内容。 */
    unsigned char test_buf[13] = {8, SEG_8, SEG_8, SEG_8, SEG_8,
                                   SEG_8, SEG_8, SEG_8, SEG_8};
    /* 先清屏，再写入测试字符串，短暂等待后再清屏，验证显示设备可用。 */
    ioctl(dfd, ZLG_DISP_RESET, 0);
    ioctl(dfd, ZLG_DISP_STR, test_buf);
    usleep(300000);

    ioctl(dfd, ZLG_DISP_RESET, 0);

    printf("✅键盘数码管初始化成功\n");
    return 0;
}

/*
 * 释放键盘及数码管资源。
 * 每个句柄独立判断有效性，允许调用方传入已关闭或未打开的 -1；
 * 两个设备都关闭后，上层应不再使用对应句柄。
 */
void key_disp_deinit(int key_fd, int disp_fd)
{
    if(key_fd >= 0) close(key_fd);
    if(disp_fd >= 0) close(disp_fd);
}
