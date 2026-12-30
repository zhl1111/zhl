/*
 * JT808协议封装与解析
 * 严格对齐《地质勘探版-车载定位数据协议V2.1》
 * 状态位：bit1=已定位、bit25=准入通过、bit26=仪器舱门开、bit27=岩芯箱锁开
 */
#include "common.h"

/* 全局消息流水号；每次构建消息头时占用一个值并递增。 */
static unsigned short g_seq = 1;

/*
 * 计算校验码：从消息头开始逐字节异或
 * len 为参与计算的字节数，调用方应保证 data 至少包含该长度。
 */
static unsigned char calc_checksum(unsigned char *data, int len)
{
    unsigned char sum = 0;
    for(int i = 0; i < len; i++)
        sum ^= data[i];
    return sum;
}

/*
 * 转义处理：0x7E -> 0x7D 0x02；0x7D -> 0x7D 0x01
 * 逐字节复制并扩展特殊字节；返回值是写入 out 的实际字节数。
 */
static int escape_packet(unsigned char *in, int in_len, unsigned char *out)
{
    int o = 0;
    for(int i = 0; i < in_len; i++)
    {
        if(in[i] == 0x7E) {
            out[o++] = 0x7D;
            out[o++] = 0x02;
        } else if(in[i] == 0x7D) {
            out[o++] = 0x7D;
            out[o++] = 0x01;
        } else {
            out[o++] = in[i];
        }
    }
    return o;
}

/*
 * 反转义处理
 * 遇到合法的 0x7D 0x02 或 0x7D 0x01 时还原对应特殊字节；
 * 未识别的转义组合保留前一个 0x7D，并继续处理后续字节。
 */
static int unescape_packet(unsigned char *in, int in_len, unsigned char *out)
{
    int o = 0;
    for(int i = 0; i < in_len; i++)
    {
        if(in[i] == 0x7D && i+1 < in_len) {
            if(in[i+1] == 0x02) {
                out[o++] = 0x7E;
                i++;
            } else if(in[i+1] == 0x01) {
                out[o++] = 0x7D;
                i++;
            } else {
                out[o++] = in[i];
            }
        } else {
            out[o++] = in[i];
        }
    }
    return o;
}

/*
 * 构建消息头（22字节）
 * 按大端序写入消息 ID、消息体属性和流水号，终端标识使用预置 BCD 数组。
 * 消息包封装项固定为四个零字节，表示本实现不分包。
 */
static int build_header(unsigned char *buf, unsigned short msg_id, unsigned short body_len)
{
    int pos = 0;
    unsigned char phone[] = PHONE_BCD;
    unsigned char termid[] = TERM_ID_BCD;

    /* 消息 ID 两字节大端序写入。 */
    buf[pos++] = (msg_id >> 8) & 0xFF;
    buf[pos++] = msg_id & 0xFF;
    /* 消息体属性低 10 位保存长度，高位由掩码清零；body_len 超过范围由调用方约束。 */
    buf[pos++] = (body_len >> 8) & 0x03;
    buf[pos++] = body_len & 0xFF;
    /* 终端手机号固定 6 字节 BCD，直接复制到消息头。 */
    memcpy(buf+pos, phone, 6);  pos += 6;
    /* 终端 ID 固定 6 字节 BCD，紧随手机号。 */
    memcpy(buf+pos, termid, 6); pos += 6;
    /* 流水号两字节大端序写入，并在本帧占用后递增。 */
    buf[pos++] = (g_seq >> 8) & 0xFF;
    buf[pos++] = g_seq & 0xFF;
    g_seq++;
    /* 消息包封装项四字节全零，表示不分包。 */
    buf[pos++] = 0x00;
    buf[pos++] = 0x00;
    buf[pos++] = 0x00;
    buf[pos++] = 0x00;
    return pos;
}

/*
 * 完整帧封装：消息头 + 消息体 + 校验码 + 首尾标识位 + 转义
 * raw 仅容纳头部、消息体和校验码；out 需要由调用方提供足够容量。
 */
static int build_full(unsigned char *out, unsigned char *body, int body_len, unsigned short msg_id)
{
    unsigned char raw[512];
    int raw_len = build_header(raw, msg_id, body_len);
    /* body_len 为正且 body 非空时复制消息体；心跳等无体报文不执行复制。 */
    if(body_len > 0 && body != NULL) {
        memcpy(raw + raw_len, body, body_len);
        raw_len += body_len;
    }
    /* 校验码覆盖消息头和消息体，不包含校验码自身及首尾标识位。 */
    unsigned char cksum = calc_checksum(raw, raw_len);
    raw[raw_len++] = cksum;

    /* 输出帧先写首标识位，对原始头体校验码进行转义后写尾标识位。 */
    int pos = 0;
    out[pos++] = 0x7E;
    int esc_len = escape_packet(raw, raw_len, out + pos);
    pos += esc_len;
    out[pos++] = 0x7E;
    return pos;
}

/************************ 上行消息构造函数 ************************/

/* 心跳报文（无消息体）：仅构造标准消息头、校验码和帧标识。 */
int build_heartbeat(unsigned char *buf)
{
    return build_full(buf, NULL, 0, MSG_HEARTBEAT);
}

/* 终端通用应答 0x0001：按应答流水号、应答消息 ID 和结果字段构造 5 字节消息体。 */
int build_terminal_ack(unsigned char *buf, unsigned short ack_seq, unsigned short ack_id, unsigned char result)
{
    unsigned char body[5];
    body[0] = (ack_seq >> 8) & 0xFF;
    body[1] = ack_seq & 0xFF;
    body[2] = (ack_id >> 8) & 0xFF;
    body[3] = ack_id & 0xFF;
    body[4] = result;
    return build_full(buf, body, 5, MSG_TERMINAL_ACK);
}

/* 位置信息汇报 0x0200：在互斥锁保护下快照共享状态并编码为大端序定位字段。 */
int build_location(unsigned char *buf)
{
    unsigned char body[128];
    int pos = 0;
    unsigned int lat_val, lon_val;
    unsigned char time_bcd[6] = {0x26, 0x12, 0x28, 0x00, 0x00, 0x00};

    /* 锁住共享状态，保证本帧内报警、状态位、坐标和速度来自一致快照。 */
    pthread_mutex_lock(&g_state.lock);

    /* 报警标志为 4 字节大端序；仅将疲劳驾驶映射到 bit2。 */
    unsigned int alarm = 0;
    if(g_state.fatigue_alarm) alarm |= (1 << 2); // bit2=疲劳驾驶
    body[pos++] = (alarm >> 24) & 0xFF;
    body[pos++] = (alarm >> 16) & 0xFF;
    body[pos++] = (alarm >> 8)  & 0xFF;
    body[pos++] = alarm & 0xFF;

    /* 状态位为 4 字节大端序；基础 bit1 表示已定位，其余位按共享状态叠加。 */
    unsigned int status = 0x02; // bit1=已定位
    if(g_state.auth_ok)     status |= (1U << 25); // bit25=准入通过
    if(g_state.access_pass) status |= (1U << 26); // bit26=仪器舱门开
    if(g_state.lock_state)  status |= (1U << 27); // bit27=岩芯箱锁开
    body[pos++] = (status >> 24) & 0xFF;
    body[pos++] = (status >> 16) & 0xFF;
    body[pos++] = (status >> 8)  & 0xFF;
    body[pos++] = status & 0xFF;

    /* 纬度按“度 × 1e6”转换为无符号整数，再按大端序写入。 */
    lat_val = (unsigned int)(g_state.lat * 1000000U);
    body[pos++] = (lat_val >> 24) & 0xFF;
    body[pos++] = (lat_val >> 16) & 0xFF;
    body[pos++] = (lat_val >> 8)  & 0xFF;
    body[pos++] = lat_val & 0xFF;

    /* 经度按“度 × 1e6”转换为无符号整数，再按大端序写入。 */
    lon_val = (unsigned int)(g_state.lon * 1000000U);
    body[pos++] = (lon_val >> 24) & 0xFF;
    body[pos++] = (lon_val >> 16) & 0xFF;
    body[pos++] = (lon_val >> 8)  & 0xFF;
    body[pos++] = lon_val & 0xFF;

    /* 高程和速度、方向均按其原始整数字段写入两个大端序字节。 */
    body[pos++] = (g_state.alt >> 8) & 0xFF;
    body[pos++] = g_state.alt & 0xFF;
    // 速度（WORD）
    body[pos++] = (g_state.speed >> 8) & 0xFF;
    body[pos++] = g_state.speed & 0xFF;
    // 方向（WORD）
    body[pos++] = (g_state.course >> 8) & 0xFF;
    body[pos++] = g_state.course & 0xFF;

    /* 固定时间 BCD 用于此构造函数；调用方不能传入动态时间。 */
    memcpy(body+pos, time_bcd, 6); pos += 6;

    /* 附加信息为里程项：ID 0x01、长度 4、值全零。 */
    body[pos++] = 0x01;
    body[pos++] = 0x04;
    body[pos++] = 0x00;
    body[pos++] = 0x00;
    body[pos++] = 0x00;
    body[pos++] = 0x00;

    /* 状态快照编码完成后立即解锁，不持锁执行完整帧封装。 */
    pthread_mutex_unlock(&g_state.lock);
    return build_full(buf, body, pos, MSG_LOCATION);
}

/* 带自定义时间的位置报文（用于轨迹批量上传）：其余定位字段同普通位置报文。 */
int build_location_with_time(unsigned char *buf, unsigned char *time_bcd)
{
    unsigned char body[128];
    int pos = 0;
    unsigned int lat_val, lon_val;

    /* 锁住共享状态，保证本帧内报警、状态位和定位数据来自一致快照。 */
    pthread_mutex_lock(&g_state.lock);

    /* 将疲劳报警映射为报警标志 bit2。 */
    unsigned int alarm = 0;
    if(g_state.fatigue_alarm) alarm |= (1 << 2);
    body[pos++] = (alarm >> 24) & 0xFF;
    body[pos++] = (alarm >> 16) & 0xFF;
    body[pos++] = (alarm >> 8)  & 0xFF;
    body[pos++] = alarm & 0xFF;

    /* 基础状态 bit1 表示已定位，随后叠加准入、舱门和岩箱锁状态。 */
    unsigned int status = 0x02;
    if(g_state.auth_ok)     status |= (1U << 25);
    if(g_state.access_pass) status |= (1U << 26);
    if(g_state.lock_state)  status |= (1U << 27);
    body[pos++] = (status >> 24) & 0xFF;
    body[pos++] = (status >> 16) & 0xFF;
    body[pos++] = (status >> 8)  & 0xFF;
    body[pos++] = status & 0xFF;

    lat_val = (unsigned int)(g_state.lat * 1000000U);
    body[pos++] = (lat_val >> 24) & 0xFF;
    body[pos++] = (lat_val >> 16) & 0xFF;
    body[pos++] = (lat_val >> 8)  & 0xFF;
    body[pos++] = lat_val & 0xFF;

    lon_val = (unsigned int)(g_state.lon * 1000000U);
    body[pos++] = (lon_val >> 24) & 0xFF;
    body[pos++] = (lon_val >> 16) & 0xFF;
    body[pos++] = (lon_val >> 8)  & 0xFF;
    body[pos++] = lon_val & 0xFF;

    body[pos++] = (g_state.alt >> 8) & 0xFF;
    body[pos++] = g_state.alt & 0xFF;
    body[pos++] = (g_state.speed >> 8) & 0xFF;
    body[pos++] = g_state.speed & 0xFF;
    body[pos++] = (g_state.course >> 8) & 0xFF;
    body[pos++] = g_state.course & 0xFF;

    /* 由调用方提供的 6 字节 BCD 时间直接写入定位消息体。 */
    memcpy(body+pos, time_bcd, 6); pos += 6;

    body[pos++] = 0x01;
    body[pos++] = 0x04;
    body[pos++] = 0x00;
    body[pos++] = 0x00;
    body[pos++] = 0x00;
    body[pos++] = 0x00;

    /* 状态快照编码完成后解锁；封装帧时不再读取共享状态。 */
    pthread_mutex_unlock(&g_state.lock);
    return build_full(buf, body, pos, MSG_LOCATION);
}

/* 身份认证报文 0x0066：消息体由 4 字节卡号和 3 字节 ASCII 授权码组成。 */
int build_auth_packet(unsigned char *buf, unsigned char *card_id, char *pwd_ascii)
{
    unsigned char body[7];
    int pos = 0;
    /* 卡号按原始字节序复制，授权码按 3 字节 ASCII 复制。 */
    memcpy(body+pos, card_id, 4); pos += 4;
    memcpy(body+pos, pwd_ascii, 3); pos += 3;
    return build_full(buf, body, 7, MSG_AUTH);
}

/*
 * 解析下行报文
 * 返回：0成功，-1失败
 * 输出：res=消息体第一个字节，msgid=消息ID，seq=流水号
 * 当前实现只做长度、反转义、校验码和固定偏移字段读取，不校验首尾标识位。
 */
int parse_down_packet(unsigned char *buf, int len, unsigned char *res, unsigned short *msgid_out, unsigned short *seq_out)
{
    /* 至少需要首尾标识位和校验码等最小结构；过短帧直接拒绝。 */
    if(len < 5) return -1;
    unsigned char raw[512];
    /* 跳过首标识位并排除尾标识位后反转义；调用方需保证输入缓冲区对应长度。 */
    int raw_len = unescape_packet(buf+1, len-2, raw);
    /* 解析所需固定字段延伸到偏移 22，因此反转义后至少需要 23 字节。 */
    if(raw_len < 23) return -1;

    /* 最后一个字节是校验码，仅对其前所有字节重新异或。 */
    unsigned char calc = calc_checksum(raw, raw_len-1);
    if(calc != raw[raw_len-1])
        return -1;

    /* 消息 ID 位于 raw[0..1]，流水号位于 raw[16..17]，消息体首字节位于 raw[22]。 */
    unsigned short msg_id = (raw[0] << 8) | raw[1];
    *msgid_out = msg_id;
    *seq_out = (raw[16] << 8) | raw[17];
    *res = raw[22];
    return 0;
}
