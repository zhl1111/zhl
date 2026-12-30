#include "common.h"
/* 仅保存本模块当前打开的 RFID 设备描述符；初值 -1 表示尚未初始化。 */
static int rfid_fd = -1;

/*
 * 打开只读 RFID 模块设备并保存文件描述符。
 * 成功返回 0，设备节点无法打开时返回 -1。
 */
int rfid_init(void)
{
    rfid_fd = open("/dev/rfid_module0", O_RDONLY);
    if(rfid_fd < 0) {
        perror("open /dev/rfid_module0 failed");
        return -1;
    }
    return 0;
}

/*
 * 从 RFID 模块读取一个 4 字节卡号。
 * 读卡前要求设备已初始化；read 必须恰好返回 4 字节，且全零卡号被视为无效。
 */
int rfid_read_card(unsigned char *card_id)
{
    /* 负描述符表示设备未打开，不能执行 read。 */
    if(rfid_fd < 0) return -1;
    /* 当前协议固定读取 4 字节；短读或读错误均不接受该卡号。 */
    int len = read(rfid_fd, card_id, 4);
    if(len != 4) return -1;
    /* 全零卡号不代表有效卡片，按读取失败处理。 */
    if(card_id[0]==0 && card_id[1]==0 && card_id[2]==0 && card_id[3]==0)
        return -1;
    return 0;
}

/*
 * 关闭 RFID 模块并释放描述符资源。
 * 当当前保存的描述符仍为非负值时执行 close；本函数不修改 rfid_fd，
 * 因此调用方应避免重复释放同一已关闭描述符。
 */
void rfid_deinit(void)
{
    if(rfid_fd >= 0) close(rfid_fd);
}
