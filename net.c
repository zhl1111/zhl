/*
 * 网络通信层
 * 负责TCP连接维护、数据收发、下行消息解析应答
 * 状态变化时立即触发位置上报，同步到平台
 */
#include "common.h"

int g_net_fd = -1;

/*
 * 状态变化立即上报一帧位置信息。
 * pkt 是本次上报使用的临时协议缓冲区；若网络尚未连接则不构造或发送，
 * 否则先由协议层生成当前位置数据，再交由底层发送。
 */
void report_status_now(void)
{
    unsigned char pkt[PACKET_BUF_SIZE];
    if(g_net_fd < 0) return;
    int len = build_location(pkt);
    net_send(pkt, len);
}

/*
 * 建立到平台的 TCP 连接。
 * socket 创建失败、地址转换或 connect 失败均返回 -1；成功时保存全局
 * 连接描述符并在互斥锁保护下将网络状态置为可用。
 */
int net_connect(void)
{
    /* AF_INET 表示 IPv4，SOCK_STREAM 表示面向连接的 TCP。 */
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if(fd < 0) {
        perror("socket create");
        return -1;
    }
    /* serv 保存平台端的地址信息，先清零可避免未初始化字段参与连接。 */
    struct sockaddr_in serv;
    memset(&serv, 0, sizeof(serv));
    serv.sin_family = AF_INET;
    serv.sin_port = htons(SERVER_PORT);
    inet_pton(AF_INET, SERVER_IP, &serv.sin_addr);

    /* connect 失败时关闭本次创建的描述符，并同步清除全局网络可用标志。 */
    if(connect(fd, (struct sockaddr*)&serv, sizeof(serv)) < 0) {
        perror("connect platform");
        close(fd);
        pthread_mutex_lock(&g_state.lock);
        g_state.net_ok = 0;
        pthread_mutex_unlock(&g_state.lock);
        return -1;
    }
    /* 连接成功后才公开描述符，后续收发线程可据此访问该连接。 */
    g_net_fd = fd;
    pthread_mutex_lock(&g_state.lock);
    g_state.net_ok = 1;
    pthread_mutex_unlock(&g_state.lock);
    printf("✅ TCP平台连接成功\n");
    return 0;
}

/*
 * 断开 TCP 连接并释放连接资源。
 * 若描述符有效则关闭它并清除全局句柄；无论描述符是否有效，都在锁保护
 * 下把网络可用状态置为不可用，避免其他线程读到过期状态。
 */
void net_disconnect(void)
{
    if(g_net_fd >= 0) {
        close(g_net_fd);
        g_net_fd = -1;
    }
    pthread_mutex_lock(&g_state.lock);
    g_state.net_ok = 0;
    pthread_mutex_unlock(&g_state.lock);
}

/*
 * 发送一段已经组装好的协议数据。
 * g_net_fd 小于 0 表示当前没有有效连接，直接返回失败；实际发送字节数
 * 或错误码由 send 的返回值向调用方传递。
 */
int net_send(unsigned char *data, int len)
{
    if(g_net_fd < 0) return -1;
    return send(g_net_fd, data, len, 0);
}

/*
 * 网络接收线程
 * 循环接收平台下行指令，解析后处理并回复终端通用应答。
 * recv_buf 保存尚未组成完整帧的接收尾部，recv_len 表示其中有效字节数；
 * 收到完整的 0x7E 包围帧后，先校验并解析，再依据消息类型更新共享状态。
 */
void *net_recv_thread(void *arg)
{
    unsigned char buf[PACKET_BUF_SIZE];
    /* recv_buf 用于拼接跨多次 recv 到达的数据；recv_len 限定有效尾部长度。 */
    unsigned char recv_buf[4096];
    int recv_len = 0;
    while(!g_exit_flag)
    {
        /* 无有效连接时等待重连窗口；只有认证成功后才尝试建立新连接。 */
        if(g_net_fd < 0) {
            sleep(3);
            pthread_mutex_lock(&g_state.lock);
            int auth_ok = g_state.auth_ok;
            pthread_mutex_unlock(&g_state.lock);
            if(auth_ok) net_connect();
            continue;
        }
        /* 只向 recv_buf 的剩余空间写入，防止接收长度超过缓冲区边界。 */
        int ret = recv(g_net_fd, recv_buf + recv_len,
                       sizeof(recv_buf) - (size_t)recv_len, 0);
        /* recv 返回 0 表示对端关闭，负数表示 I/O 错误；两者都按断线处理。 */
        if(ret <= 0) {
            printf("❌网络断开，3s后重连\n");
            net_disconnect();
            recv_len = 0;
            beep_off();
            sleep(3);
            continue;
        }
        recv_len += ret;

        /* 在已接收尾部中寻找首对 0x7E 分隔符，形成一帧候选数据。 */
        int frame_start = -1;
        int frame_end = -1;
        for(int i = 0; i < recv_len; i++) {
            if(recv_buf[i] == 0x7E) {
                if(frame_start < 0) frame_start = i;
                else {
                    frame_end = i;
                    break;
                }
            }
        }
        /* 尚未找到起始分隔符时丢弃当前尾部，等待后续数据重新定位。 */
        if(frame_start < 0) {
            recv_len = 0;
            continue;
        }
        if(frame_end < 0) continue;

        /* frame_len 包含首尾分隔符；复制完整候选帧后移除它及之前的数据。 */
        int frame_len = frame_end - frame_start + 1;
        memcpy(buf, recv_buf + frame_start, frame_len);
        memmove(recv_buf, recv_buf + frame_end + 1, recv_len - frame_end - 1);
        recv_len -= frame_end + 1;

        /* 解析结果 result 是业务应答码，msgid/seq 分别用于分支处理和应答回填。 */
        unsigned char result;
        unsigned short msgid, seq;
        if(parse_down_packet(buf, frame_len, &result, &msgid, &seq) < 0) {
            printf("下行报文校验失败，len=%d\n", frame_len);
            continue;
        }
        /* 无论业务应答码为何，本次收到的有效帧都回复终端通用应答 0x0001。 */
        unsigned char ack_buf[PACKET_BUF_SIZE];
        int ack_len = build_terminal_ack(ack_buf, seq, msgid, 0);
        net_send(ack_buf, ack_len);

        /* status_changed 标记本帧是否需要在锁外立即上报最新状态。 */
        int status_changed = 0;
        /* 以下共享状态由全局互斥锁保护，避免接收线程与其他线程竞争更新。 */
        pthread_mutex_lock(&g_state.lock);
        switch(msgid)
        {
            case MSG_AUTH_ACK: /* 平台准入认证应答：更新认证及等待状态，并控制舱门舵机。 */
                if(result == 0x01) {
                    g_state.auth_ok = 1;
                    g_state.access_pass = 0;
                    g_state.auth_wait_timer = 0;
                    g_state.auth_wait_done = 0;
                    g_state.rock_unlock_allowed = 0;
                    servo_set_angle(0);
                    printf("✅平台返回认证通过，舱门已闭锁，开始等待疲劳预警\n");
                } else {
                    g_state.auth_ok = 0;
                    g_state.access_pass = 0;
                    servo_set_angle(0);
                    printf("❌平台返回认证失败\n");
                }
                status_changed = 1;
                break;

            case MSG_LOCK_CTRL: /* 平台舱门锁控制：应答码决定通行许可和舵机角度。 */
                if(result == 0x01) {
                    g_state.access_pass = 1;
                    servo_set_angle(90);
                } else {
                    g_state.access_pass = 0;
                    servo_set_angle(0);
                }
                status_changed = 1;
                break;

            case MSG_FATIGUE_CMD: /* 疲劳/超时作业控制：同时更新报警状态、等待完成标志及蜂鸣器。 */
                beep_off();
                if(result == 0) {
                    g_state.fatigue_alarm = 0;
                    if(g_state.auth_wait_done) {
                        g_state.rock_unlock_allowed = 1;
                    }
                    printf("平台下发：疲劳/超时报警解除，岩箱解锁允许=%d\n",
                           g_state.rock_unlock_allowed);
                } else if(result == 1 || result == 2) {
                    g_state.fatigue_alarm = result;
                    g_state.auth_wait_done = 1;
                    beep_on();
                    printf("⚠️平台下发作业状态：%d，蜂鸣器启动\n", result);
                }
                status_changed = 1;
                break;

            default: /* 当前协议未定义的消息类型不修改共享状态。 */
                break;
        }
        pthread_mutex_unlock(&g_state.lock);

        /* 只有已识别且确实改变状态的下行消息才立即生成并发送位置上报。 */
        if(status_changed) report_status_now();
    }
    return NULL;
}
