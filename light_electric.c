/*
 * 光电开关驱动适配层。
 * read 只在状态变化时产生数据，因此以非阻塞方式轮询，主线程仍能累计超时。
 */
#include "common.h"

/* 光电开关设备文件描述符；初始-1表示尚未成功打开。 */
static int light_fd = -1;

int light_electric_init(void)
{
    /* 以读写方式打开光电开关设备节点，失败时不能进行后续配置或读取。 */
    light_fd = open("/dev/light_E", O_RDWR);
    if(light_fd < 0) {
        /* 输出具体的打开失败原因，供调用方判断初始化是否成功。 */
        perror("open /dev/light_E failed");
        return -1;
    }
    /* 在原有打开标志基础上增加O_NONBLOCK，使设备状态变化的数据可轮询读取，
     * 读取不到数据时不阻塞调用线程。 */
    fcntl(light_fd, F_SETFL, fcntl(light_fd, F_GETFL) | O_NONBLOCK);
    printf("✅光电开关初始化成功\n");
    return 0;
}

/*
 * 读取光电开关状态（状态变化时返回）
 * 返回：0成功，state=1遮挡，state=0无遮挡（与 light_electric_test.c 一致）
 */
int light_electric_read(int *state)
{
    /* 临时保存设备读取到的状态值；只有完整读取一次int后才更新调用方。 */
    int val = 0;
    /* 描述符无效时表示未初始化或已释放，直接报告读取失败。 */
    if(light_fd < 0) return -1;

    /* 非阻塞读取状态变化数据；没有完整int数据或发生错误时均视为本次读取失败。 */
    int ret = read(light_fd, &val, sizeof(int));
    if(ret != sizeof(int)) return -1;
    /* 仅在读取到完整状态值时写回调用方，避免部分或无效数据污染状态。 */
    *state = val;
    return 0;
}

void light_electric_deinit(void)
{
    /* 仅在描述符有效时关闭设备；关闭后由调用方保证不再读取该设备。 */
    if(light_fd >= 0) close(light_fd);
}
