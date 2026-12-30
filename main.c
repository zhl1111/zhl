#include "common.h"

/* 全局共享运行状态；多线程读写其字段前后均需配合 g_state.lock。 */
GlobalState g_state;
/* 由信号处理或主循环置位，用于通知各工作线程退出。 */
int g_exit_flag = 0;
/* 外设文件描述符；负值表示尚未打开或不可用。 */
static int g_disp_fd = -1;
static int g_key_fd = -1;

/* 数码管显示互斥锁，保护多线程并发操作 */
static pthread_mutex_t g_seg_lock = PTHREAD_MUTEX_INITIALIZER;
static char g_seg_last[16] = {0};

/************************ 信号处理 ************************/
/* SIGINT 回调：只置退出标志并关闭受控输出，避免在信号上下文中执行复杂资源清理。 */
static void sigint_handler(int sig)
{
    (void)sig;
    printf("\n====退出程序====\n");
    g_exit_flag = 1;
    beep_off();
    servo_set_angle(0);
    rgb_led_set(0,0,0);
}

/************************ 数码管段码表 ************************/
/* 将一个可显示字符转换为 ZLG72128 的段码；不支持字符统一显示为空。 */
static unsigned char seg_code(char ch)
{
    switch (ch) {
    case '0': return 0x3f;
    case '1': return 0x06;
    case '2': return 0x5b;
    case '3': return 0x4f;
    case '4': return 0x66;
    case '5': return 0x6d;
    case '6': return 0x7d;
    case '7': return 0x07;
    case '8': return 0x7f;
    case '9': return 0x6f;
    case 'A': case 'a': return 0x77;
    case 'B': case 'b': return 0x7c;
    case 'C': case 'c': return 0x39;
    case 'D': case 'd': return 0x5e;
    case 'E': case 'e': return 0x79;
    case 'F': case 'f': return 0x71;
    case 'G': case 'g': return 0x7D;
    case 'P': case 'p': return 0x73;
    case 'H': case 'h': return 0x76;
    case 'L': case 'l': return 0x38;
    case 'I': case 'i': return 0x06;
    case 'T': case 't': return 0x78;
    case 'R': case 'r': return 0x50;
    case 'N': case 'n': return 0x54;
    case 'S': case 's': return 0x6D;
    case 'U': case 'u': return 0x3E;
    case 'O': case 'o': return 0x3F;
    case 'Y': case 'y': return 0x6E;
    case '-': return 0x40;
    case '_': return 0x08;
    case ' ': case '\0': return 0x00;
    default: return 0x00;
    }
}

/************************ 数码管核心操作：zlg72128_j_new 原生接口 ************************/

/* 清除数码管内容，并同步清空上次显示缓存。 */
static void disp_clear_all(void)
{
    if(g_disp_fd < 0) return;

    pthread_mutex_lock(&g_seg_lock);
    ioctl(g_disp_fd, ZLG_DISP_RESET, 0);
    g_seg_last[0] = '\0';
    pthread_mutex_unlock(&g_seg_lock);
}

/* 对文本去重并截断到数码管可显示长度，随后通过原生 ioctl 下发段码。 */
static void disp_show_text(const char *text)
{
    if(g_disp_fd < 0 || text == NULL) return;

    pthread_mutex_lock(&g_seg_lock);
    if (strncmp(text, g_seg_last, sizeof(g_seg_last) - 1) == 0) {
        pthread_mutex_unlock(&g_seg_lock);
        return;
    }

    unsigned char seg_buf[13];
    int len = (int)strlen(text);
    if (len > 12) len = 12;

    seg_buf[0] = (unsigned char)len;
    for (int i = 0; i < len; i++) {
        seg_buf[i + 1] = seg_code(text[i]);
    }
    ioctl(g_disp_fd, ZLG_DISP_RESET, 0);
    ioctl(g_disp_fd, ZLG_DISP_STR, seg_buf);

    strncpy(g_seg_last, text, sizeof(g_seg_last)-1);
    pthread_mutex_unlock(&g_seg_lock);
}

/* 将 4 字节卡号格式化为 8 位十六进制文本并显示。 */
static void disp_show_card_id(unsigned char *card_id)
{
    char buf[9];
    sprintf(buf, "%02X%02X%02X%02X",
            card_id[0], card_id[1], card_id[2], card_id[3]);
    disp_show_text(buf);
}

/* 将授权码右对齐显示；输入超过可显示宽度时截断。 */
static void disp_show_pwd(char *pwd)
{
    char buf[13] = "        ";
    int len = strlen(pwd);
    if(len > 12) len = 12;
    for(int i = 0; i < len; i++) {
        buf[8 - len + i] = pwd[i];
    }
    disp_show_text(buf);
}

/* 将“YYMMDD”和“hhmmss”形式的十进制字符转换为 6 字节 BCD；调用方负责确保长度有效。 */
static void str_to_bcd_time(char *date_str, char *time_str, unsigned char *bcd_out)
{
    bcd_out[0] = ((date_str[0]-'0') << 4) | (date_str[1]-'0');
    bcd_out[1] = ((date_str[2]-'0') << 4) | (date_str[3]-'0');
    bcd_out[2] = ((date_str[4]-'0') << 4) | (date_str[5]-'0');
    bcd_out[3] = ((time_str[0]-'0') << 4) | (time_str[1]-'0');
    bcd_out[4] = ((time_str[2]-'0') << 4) | (time_str[3]-'0');
    bcd_out[5] = ((time_str[4]-'0') << 4) | (time_str[5]-'0');
}

/************************ RGB状态灯线程 ************************/
/* 独立状态灯线程：启动闪烁后按报警、断网、正常三种状态选择不同节奏。 */
void *led_status_thread(void *arg)
{
    int boot_tick = 0;

    /* 启动阶段：绿灯快闪约 3 秒；退出标志置位时提前结束。 */
    while(!g_exit_flag && boot_tick < 6) {
        rgb_led_set(0, 1, 0);
        usleep(200000);
        rgb_led_set(0, 0, 0);
        usleep(300000);
        boot_tick++;
    }

    /* 正常运行阶段：每次循环先快照共享状态，避免持锁执行延时和硬件调用。 */
    while(!g_exit_flag)
    {
        pthread_mutex_lock(&g_state.lock);
        int fatigue = g_state.fatigue_alarm;
        int net_ok = g_state.net_ok;
        pthread_mutex_unlock(&g_state.lock);

        /* 疲劳报警优先级最高，红绿蓝组合闪烁。 */
        if(fatigue > 0) {
            rgb_led_set(1,0,0); usleep(100000);
            rgb_led_set(0,0,0); usleep(50000);
            rgb_led_set(1,0,0); usleep(100000);
            rgb_led_set(0,0,0); usleep(50000);
            rgb_led_set(0,1,0); usleep(100000);
            rgb_led_set(0,0,0); usleep(50000);
            rgb_led_set(0,1,0); usleep(100000);
            rgb_led_set(0,0,0); usleep(50000);
            rgb_led_set(0,0,1); usleep(100000);
            rgb_led_set(0,0,0); usleep(50000);
            rgb_led_set(0,0,1); usleep(100000);
            rgb_led_set(0,0,0); usleep(350000);
        } else if(!net_ok) {
            /* 网络未连接时使用红绿蓝渐次闪烁提示。 */
            rgb_led_set(1,0,0); usleep(300000);
            rgb_led_set(0,0,0); usleep(200000);
            rgb_led_set(0,1,0); usleep(300000);
            rgb_led_set(0,0,0); usleep(200000);
            rgb_led_set(0,0,1); usleep(300000);
            rgb_led_set(0,0,0); usleep(200000);
        } else {
            /* 网络正常且无报警时以绿色短亮表示心跳。 */
            rgb_led_set(0, 1, 0);
            usleep(200000);
            rgb_led_set(0, 0, 0);
            sleep(1);
        }
    }
    rgb_led_set(0,0,0);
    return NULL;
}

/************************ 数码管轮询线程（5个页面） ************************/
/* 按键线程：认证后读取按键翻页，长时间无操作时自动轮播五个页面。 */
void *disp_monitor_thread(void *arg)
{
    struct input_event ev;
    int tick = 0;

    while(!g_exit_flag)
    {
        pthread_mutex_lock(&g_state.lock);
        int auth_ok = g_state.auth_ok;
        int page = g_state.disp_page;
        pthread_mutex_unlock(&g_state.lock);

        /* 未认证时不读键盘，避免与认证线程争抢同一输入设备事件。 */
        if(!auth_ok) {
            usleep(100000);
            tick++;
            continue;
        }

        /* 认证通过后仅处理按键按下事件；按键更新页面并停止自动轮播。 */
        int r = read(g_key_fd, &ev, sizeof(ev));
        if(r > 0 && ev.type == EV_KEY && ev.value == 1)
        {
            pthread_mutex_lock(&g_state.lock);
            g_state.last_key_time = tick;
            g_state.auto_disp = 0;
            pthread_mutex_unlock(&g_state.lock);

            if(ev.code == ZLG_KEY_A) {
                /* A 键向前翻页，加最大页数后取模以避免负索引。 */
                pthread_mutex_lock(&g_state.lock);
                g_state.disp_page = (g_state.disp_page - 1 + DISP_PAGE_MAX) % DISP_PAGE_MAX;
                page = g_state.disp_page;
                pthread_mutex_unlock(&g_state.lock);
            } else if(ev.code == ZLG_KEY_B) {
                /* B 键向后翻页并立即刷新本轮页面快照。 */
                pthread_mutex_lock(&g_state.lock);
                g_state.disp_page = (g_state.disp_page + 1) % DISP_PAGE_MAX;
                page = g_state.disp_page;
                pthread_mutex_unlock(&g_state.lock);
            }
        }

        /* tick 单位约为 100ms：10 秒无按键后启用自动轮播，每 5 秒切一页。 */
        pthread_mutex_lock(&g_state.lock);
        if(tick - g_state.last_key_time > 100) {
            g_state.auto_disp = 1;
        }
        if(g_state.auto_disp && tick % 50 == 0) {
            g_state.disp_page = (g_state.disp_page + 1) % DISP_PAGE_MAX;
            page = g_state.disp_page;
        }
        pthread_mutex_unlock(&g_state.lock);

        /* 根据当前页面读取对应共享状态并调用数码管显示函数。 */
        if(page == DISP_PAGE_CARD) {
            pthread_mutex_lock(&g_state.lock);
            disp_show_card_id(g_state.card_id);
            pthread_mutex_unlock(&g_state.lock);
        } else if(page == DISP_PAGE_PWD) {
            pthread_mutex_lock(&g_state.lock);
            disp_show_pwd(g_state.auth_pwd);
            pthread_mutex_unlock(&g_state.lock);
        } else if(page == DISP_PAGE_DOOR1) {
            pthread_mutex_lock(&g_state.lock);
            int door1 = g_state.access_pass;
            pthread_mutex_unlock(&g_state.lock);
            disp_show_text(door1 ? "1-OPEN" : "1-LOCK");
        } else if(page == DISP_PAGE_DOOR2) {
            pthread_mutex_lock(&g_state.lock);
            int door2 = g_state.lock_state;
            pthread_mutex_unlock(&g_state.lock);
            disp_show_text(door2 ? "2-OPEN" : "2-LOCK");
        } else if(page == DISP_PAGE_ALARM) {
            pthread_mutex_lock(&g_state.lock);
            int alm = g_state.fatigue_alarm;
            pthread_mutex_unlock(&g_state.lock);
            disp_show_text(alm ? "ALARM" : "-----");
        }

        usleep(100000);
        tick++;
    }
    return NULL;
}

/************************ 光电开关检测线程（轮询状态变化，独立累计开锁超时） ************************/
/* 光电检测线程：识别岩芯箱锁状态变化，结合平台准入和首次遮挡规则控制开锁。 */
void *light_detect_thread(void *arg)
{
    int last_state = 0;
    int cur_raw = 0;
    int lock_open = 0;
    int first_obstruction = 1;

    /* 驱动首次读取到遮挡时直接按开锁状态初始化，避免启动后把既有状态误判为闭锁。 */
    if(light_electric_read(&cur_raw) == 0) {
        last_state = cur_raw;
        if(cur_raw == 1) {
            lock_open = 1;
            first_obstruction = 0;
        }
    }
    pthread_mutex_lock(&g_state.lock);
    g_state.lock_state = lock_open;
    g_state.door_open_timer = 0;
    g_state.fatigue_alarm = 0;
    pthread_mutex_unlock(&g_state.lock);

    while(!g_exit_flag)
    {
        int cur = 0;
        int has_event = (light_electric_read(&cur) == 0);
        pthread_mutex_lock(&g_state.lock);
        int rock_allowed = g_state.rock_unlock_allowed;
        pthread_mutex_unlock(&g_state.lock);

        /* 遮挡且允许开锁时设置开锁状态；首次遮挡不受平台准入位限制。 */
        if(has_event && cur == 1 && (rock_allowed || first_obstruction) && !lock_open) {
            lock_open = 1;
            first_obstruction = 0;
            printf("岩芯箱锁状态变化: %s\n", lock_open ? "开锁" : "闭锁");
            pthread_mutex_lock(&g_state.lock);
            g_state.lock_state = lock_open;
            g_state.access_pass = 0;

            if(lock_open) {
                g_state.door_open_timer = 0;
            } else {
                g_state.fatigue_alarm = 0;
                g_state.door_open_timer = 0;
                beep_off();
            }
            int report_access = g_state.access_pass;
            int report_lock = g_state.lock_state;
            pthread_mutex_unlock(&g_state.lock);
            printf("岩芯箱锁状态上报: instrument=%d rock=%d\n",
                   report_access, report_lock);
            report_status_now();
            last_state = cur;
        } else if(has_event && cur == 1 && !rock_allowed && last_state != cur) {
            /* 平台疲劳预警未解除时拒绝开锁，并记录本次遮挡以避免重复提示。 */
            printf("光电遮挡，但平台疲劳预警尚未解除，暂不打开岩箱\n");
            last_state = cur;
        } else if(has_event && cur != last_state) {
            /* 非遮挡状态变化视为闭锁，清除门禁、报警和计时相关状态。 */
            lock_open = 0;
            printf("岩芯箱锁状态变化: 闭锁\n");
            pthread_mutex_lock(&g_state.lock);
            g_state.lock_state = 0;
            g_state.access_pass = 0;
            g_state.fatigue_alarm = 0;
            g_state.door_open_timer = 0;
            beep_off();
            pthread_mutex_unlock(&g_state.lock);
            report_status_now();
            last_state = cur;
        }

        usleep(100000);
    }
    return NULL;
}

/************************ 独立开锁计时线程（不依赖阻塞光电 read） ************************/
/* 独立计时线程：岩箱开锁后累计秒数，达到阈值触发报警并周期上报。 */
void *lock_timer_thread(void *arg)
{
    (void)arg;
    int report_tick = 0;

    while(!g_exit_flag) {
        pthread_mutex_lock(&g_state.lock);
        int auth_ok = g_state.auth_ok;
        int lock_open = g_state.lock_state;
        int alarm_triggered = 0;
        (void)auth_ok;

        /* 每秒累计开锁时间；首次达到 60 秒时触发蜂鸣器报警。 */
        if(lock_open) {
            g_state.door_open_timer++;
            if(g_state.door_open_timer >= 60 && g_state.fatigue_alarm == 0) {
                g_state.fatigue_alarm = 1;
                beep_on();
                printf("⚠️岩芯箱锁打开超时60秒，触发报警\n");
                alarm_triggered = 1;
            }
        }
        int timer = g_state.door_open_timer;
        pthread_mutex_unlock(&g_state.lock);

        /* 报警刚触发时立即上报状态。 */
        if(alarm_triggered) {
            report_status_now();
        }

        /* 开锁期间每 5 秒补充一次状态上报；闭锁后重置周期计数。 */
        if(lock_open) {
            report_tick++;
            if(report_tick >= 5) {
                report_tick = 0;
                printf("开锁计时：%d秒\n", timer);
                report_status_now();
            }
        } else {
            report_tick = 0;
        }

        sleep(1);
    }
    return NULL;
}

/************************ 周期上报线程 ************************/
/* 周期线程：认证后读取轨迹文件推进定位，并按固定周期发送位置和心跳。 */
void *report_thread(void *arg)
{
    unsigned char pkt[PACKET_BUF_SIZE];
    FILE *fp = NULL;
    int tick = 0;
    char date[16], time[16];
    double lon, lat;
    int alt, speed, course, sat;
    double mile;
    char line[256];

    while(!g_exit_flag)
    {
        pthread_mutex_lock(&g_state.lock);
        int auth_ok = g_state.auth_ok;
        pthread_mutex_unlock(&g_state.lock);

        /* 首次认证成功时打开轨迹文件；打开失败只告警，不阻止后续周期上报。 */
        if(auth_ok && fp == NULL)
        {
            fp = fopen("./gps_track.txt", "r");
            if(fp == NULL) printf("warning: gps_track.txt open failed\n");
        }

        /* 从轨迹文件逐行读取；到达文件尾后回绕，继续循环回放数据。 */
        if(auth_ok && fp != NULL)
        {
            if(fgets(line, sizeof(line), fp) == NULL) {
                rewind(fp);
                fgets(line, sizeof(line), fp);
            }
            /* 至少解析 5 个字段才更新共享定位状态，后续字段按格式继续解析。 */
            if(sscanf(line,"%s %s %lf %lf %d %d %d %d %lf",
                     date, time, &lon, &lat, &alt, &speed, &course, &sat, &mile) >= 5)
            {
                pthread_mutex_lock(&g_state.lock);
                g_state.lat = lat;
                g_state.lon = lon;
                g_state.alt = alt;
                g_state.speed = speed * 10;
                g_state.course = course;
                pthread_mutex_unlock(&g_state.lock);
            }

        }
        tick++;
        /* 每 5 秒发送一次位置报文。 */
        if(tick % 5 == 0) {
            int len = build_location(pkt);
            net_send(pkt, len);
        }
        /* 每 30 秒发送一次心跳报文。 */
        if(tick % 30 == 0) {
            int len = build_heartbeat(pkt);
            net_send(pkt, len);
        }
        sleep(1);
    }
    if(fp != NULL) fclose(fp);
    return NULL;
}

/************************ 认证业务线程 ************************/
/*
 * 业务逻辑：
 * 1. 舵机初始默认开锁
 * 2. 刷卡认证通过后，舵机关锁
 * 3. 保存授权码，用于第二页显示
 */
/* 认证线程：依次完成刷卡、按键确认、三位授权码输入、联网和平台应答等待。 */
void *access_thread(void *arg)
{
    unsigned char card_id[4];
    char pwd_ascii[4] = {0};
    unsigned char buf[PACKET_BUF_SIZE];

    while(!g_exit_flag)
    {
        pthread_mutex_lock(&g_state.lock);
        int auth_ok = g_state.auth_ok;
        pthread_mutex_unlock(&g_state.lock);

        /* 已认证时仅等待退出，避免重复进入认证流程。 */
        if(auth_ok) {
            sleep(1);
            continue;
        }

        printf("\n=========请刷卡进行队员身份认证=========\n");
        disp_clear_all();

        /* 阶段 1：轮询等待有效 RFID 卡号，退出标志置位时结束等待。 */
        while(!g_exit_flag && rfid_read_card(card_id) != 0)
            usleep(200000);
        if(g_exit_flag) break;

        printf("读到有效RFID卡号: %02X %02X %02X %02X\n",
               card_id[0], card_id[1], card_id[2], card_id[3]);
        disp_show_card_id(card_id);
        printf("请按 * 确认卡号，确认后输入授权码\n");

        /* 阶段 2：按星号确认卡号，确认后清屏进入授权码输入。 */
        int card_confirmed = 0;
        struct input_event ev;
        while(!g_exit_flag && !card_confirmed)
        {
            int r = read(g_key_fd, &ev, sizeof(ev));
            if(r > 0 && ev.type == EV_KEY && ev.value == 1)
            {
                if(ev.code == ZLG_KEY_STAR) {
                    card_confirmed = 1;
                    disp_clear_all();
                    printf("✅卡号确认，请输入3位授权码，#确认，*清空\n");
                }
            }
            usleep(50000);
        }
        if(g_exit_flag) break;

        /* 阶段 3：最多保存三位数字；星号清空，井号仅在恰好三位时提交。 */
        memset(pwd_ascii, 0, sizeof(pwd_ascii));
        int idx = 0;
        int submit = 0;
        while(!g_exit_flag && !submit)
        {
            int r = read(g_key_fd, &ev, sizeof(ev));
            if(r > 0 && ev.type == EV_KEY && ev.value == 1)
            {
                switch(ev.code)
                {
                    case ZLG_KEY_0:
                        if(idx<3) { pwd_ascii[idx++]='0'; disp_show_pwd(pwd_ascii); }
                        break;
                    case ZLG_KEY_1:
                        if(idx<3) { pwd_ascii[idx++]='1'; disp_show_pwd(pwd_ascii); }
                        break;
                    case ZLG_KEY_2:
                        if(idx<3) { pwd_ascii[idx++]='2'; disp_show_pwd(pwd_ascii); }
                        break;
                    case ZLG_KEY_3:
                        if(idx<3) { pwd_ascii[idx++]='3'; disp_show_pwd(pwd_ascii); }
                        break;
                    case ZLG_KEY_4:
                        if(idx<3) { pwd_ascii[idx++]='4'; disp_show_pwd(pwd_ascii); }
                        break;
                    case ZLG_KEY_5:
                        if(idx<3) { pwd_ascii[idx++]='5'; disp_show_pwd(pwd_ascii); }
                        break;
                    case ZLG_KEY_6:
                        if(idx<3) { pwd_ascii[idx++]='6'; disp_show_pwd(pwd_ascii); }
                        break;
                    case ZLG_KEY_7:
                        if(idx<3) { pwd_ascii[idx++]='7'; disp_show_pwd(pwd_ascii); }
                        break;
                    case ZLG_KEY_8:
                        if(idx<3) { pwd_ascii[idx++]='8'; disp_show_pwd(pwd_ascii); }
                        break;
                    case ZLG_KEY_9:
                        if(idx<3) { pwd_ascii[idx++]='9'; disp_show_pwd(pwd_ascii); }
                        break;
                    case ZLG_KEY_STAR: // *清空密码
                        memset(pwd_ascii, 0, sizeof(pwd_ascii));
                        idx = 0;
                        disp_clear_all();
                        break;
                    case ZLG_KEY_SHARP: // #提交认证
                        if(idx == 3) {
                            submit = 1;
                            printf("输入密码：%c%c%c\n", pwd_ascii[0], pwd_ascii[1], pwd_ascii[2]);
                        }
                        break;
                    default: break;
                }
            }
            usleep(50000);
        }
        if(g_exit_flag) break;

        /* 阶段 4：保存认证输入并重置门禁、计时和显示状态，随后建立平台连接。 */
        pthread_mutex_lock(&g_state.lock);
        memcpy(g_state.card_id, card_id, 4);
        memcpy(g_state.auth_pwd, pwd_ascii, 4);
        g_state.disp_page = DISP_PAGE_CARD;
        g_state.auto_disp = 1;
        g_state.access_pass = 0;
        g_state.lock_state = 0;
        g_state.door_open_timer = 0;
        g_state.last_key_time = 0;
        g_state.door_open_timer = 0;
        pthread_mutex_unlock(&g_state.lock);

        /* 平台连接失败时每 3 秒重试，退出标志置位后停止重试。 */
        printf("刷卡信息和授权码已提交，建立TCP平台连接...\n");
        while(!g_exit_flag && net_connect() != 0) {
            printf("平台连接失败，3s后重试\n");
            sleep(3);
        }
        if(g_exit_flag) break;

        printf("上报0x0066勘探队员身份认证报文...\n");
        int len = build_auth_packet(buf, card_id, pwd_ascii);
        net_send(buf, len);

        /* 发送认证报文后最多等待 3 秒；应答成功则舵机关锁并结束本轮认证。 */
        int wait = 0;
        while(!g_exit_flag && wait < 3)
        {
            pthread_mutex_lock(&g_state.lock);
            int ok = g_state.auth_ok;
            pthread_mutex_unlock(&g_state.lock);
            if(ok == 1) {
                // 认证通过：舵机关锁
                servo_set_angle(0);
                pthread_mutex_lock(&g_state.lock);
                g_state.access_pass = 0;
                pthread_mutex_unlock(&g_state.lock);
                printf("✅身份认证通过，仪器舱门上锁，进入轮询显示\n");
                break;
            }
            sleep(1);
            wait++;
        }

        /* 超过等待窗口仍未认证成功时提示重新刷卡。 */
        pthread_mutex_lock(&g_state.lock);
        int ok = g_state.auth_ok;
        pthread_mutex_unlock(&g_state.lock);
        if(!ok) {
            printf("❌认证失败，请重新刷卡\n");
            disp_show_text("Err");
            sleep(2);
        }
    }
    return NULL;
}

/************************ 批量上传轨迹 ************************/
/* 读取轨迹文本文件逐行解析，使用各条记录自己的时间并发送定位报文。 */
int upload_track_file(char *filename)
{
    FILE *fp = fopen(filename, "r");
    if(!fp) {
        printf("❌打开轨迹文件 %s 失败\n", filename);
        return -1;
    }
    printf("开始批量上传轨迹文件：%s\n", filename);

    unsigned char pkt[PACKET_BUF_SIZE];
    char line[256];
    char date[16], time_str[16];
    double lon, lat;
    int alt, speed, course, sat;
    double mile;
    int cnt = 0;
    unsigned char time_bcd[6];

    /* 文件打开后逐行处理；遇到退出标志或格式不足的行按既定规则跳过。 */
    while(fgets(line, sizeof(line), fp) != NULL)
    {
        if(g_exit_flag) break;
        if(sscanf(line,"%s %s %lf %lf %d %d %d %d %lf",
                 date, time_str, &lon, &lat, &alt, &speed, &course, &sat, &mile) < 5)
            continue;

        str_to_bcd_time(date, time_str, time_bcd);

        pthread_mutex_lock(&g_state.lock);
        g_state.lat = lat;
        g_state.lon = lon;
        g_state.alt = alt;
        g_state.speed = speed * 10;
        g_state.course = course;
        pthread_mutex_unlock(&g_state.lock);

        int len = build_location_with_time(pkt, time_bcd);
        net_send(pkt, len);
        cnt++;
        usleep(100000);
    }
    /* 无论正常结束还是退出标志中断，都在函数返回前关闭文件。 */
    fclose(fp);
    printf("✅批量上传完成，共发送 %d 条定位数据\n", cnt);
    return 0;
}

/************************ 命令帮助 ************************/
/* 打印支持的命令及参数格式，不改变运行状态。 */
static void print_help(void)
{
    printf("===== 支持命令 =====\n");
    printf("help / ?       显示帮助\n");
    printf("info           查看当前状态\n");
    printf("uppath <文件>   批量上传历史轨迹\n");
    printf("door open      手动开仪器舱门\n");
    printf("door close     手动关仪器舱门\n");
    printf("beep on        蜂鸣器测试开\n");
    printf("beep off       蜂鸣器测试关\n");
    printf("alarm clear    手动清除超时报警\n");
    printf("logout         注销回到刷卡界面\n");
    printf("exit / quit    退出程序\n");
}

/* 在互斥锁保护下快照并打印关键运行状态。 */
static void print_info(void)
{
    pthread_mutex_lock(&g_state.lock);
    printf("===== 当前状态 =====\n");
    printf("网络状态：%s\n", g_state.net_ok ? "已连接" : "未连接");
    printf("认证状态：%s\n", g_state.auth_ok ? "已认证" : "未认证");
    printf("仪器舱门：%s\n", g_state.access_pass ? "开锁" : "闭锁");
    printf("岩芯箱锁：%s\n", g_state.lock_state ? "开锁" : "闭锁");
    printf("疲劳报警：%d\n", g_state.fatigue_alarm);
    printf("开门计时：%d秒\n", g_state.door_open_timer);
    printf("经纬度：%.6f, %.6f\n", g_state.lat, g_state.lon);
    printf("速度：%d (1/10km/h)\n", g_state.speed);
    pthread_mutex_unlock(&g_state.lock);
}

/************************ 主函数 ************************/
/* 程序入口：初始化外设和共享状态，启动工作线程，处理命令行，并统一清理资源。 */
int main(void)
{
    signal(SIGINT, sigint_handler);
    printf("========课题一【地质勘探车辆准入与人员定位终端】========\n");

    /* 全局状态初始化：先清零，再填充定位、显示和轮播的初始值。 */
    memset(&g_state, 0, sizeof(g_state));
    pthread_mutex_init(&g_state.lock, NULL);
    g_state.lat = 38.123478;
    g_state.lon = 114.999762;
    g_state.alt = 70;
    g_state.speed = 0;
    g_state.course = 0;
    g_state.disp_page = DISP_PAGE_CARD;
    g_state.auto_disp = 1;

    /* 外设初始化：依次打开设备并为按键设置非阻塞读取。 */
    printf("外设初始化...\n");
    rfid_init();
    key_disp_init(&g_key_fd, &g_disp_fd);
    fcntl(g_key_fd, F_SETFL, fcntl(g_key_fd, F_GETFL) | O_NONBLOCK);
    servo_init();
    beep_init();
    light_electric_init();
    rgb_led_init();

    /* 初始舵机开、岩箱闭锁，保持硬件动作与共享状态一致。 */
    servo_set_angle(90);
    g_state.access_pass = 1;
    g_state.lock_state = 0;
    printf("仪器舱门初始状态：开锁，岩箱初始状态：闭锁\n");

    /* 创建状态灯、显示、光电、计时、网络接收、周期上报和认证等业务线程。 */
    pthread_t t_led, t_disp, t_light, t_lock_timer, t_recv, t_report, t_access;
    pthread_create(&t_led, NULL, led_status_thread, NULL);
    pthread_create(&t_disp, NULL, disp_monitor_thread, NULL);
    pthread_create(&t_light, NULL, light_detect_thread, NULL);
    pthread_create(&t_lock_timer, NULL, lock_timer_thread, NULL);
    pthread_create(&t_recv, NULL, net_recv_thread, NULL);
    pthread_create(&t_report, NULL, report_thread, NULL);
    pthread_create(&t_access, NULL, access_thread, NULL);

    /* 主线程负责命令行交互；读取到 EOF 时退出循环。 */
    printf("\n输入 help 查看命令列表\n");
    char cmd[128];
    while(!g_exit_flag)
    {
        printf("> ");
        if(fgets(cmd, sizeof(cmd), stdin) == NULL) break;
        cmd[strcspn(cmd, "\r\n")] = 0;

        /* help/?：打印帮助。 */
        if(strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
            print_help();
        }
        /* info：打印受锁保护的运行状态。 */
        else if(strcmp(cmd, "info") == 0) {
            print_info();
        }
        /* uppath：将命令后首个空格之后的文本作为轨迹文件名。 */
        else if(strncmp(cmd, "uppath ", 7) == 0) {
            char *file = cmd + 7;
            upload_track_file(file);
        }
        /* door open：同步舵机和共享门禁状态并立即上报。 */
        else if(strcmp(cmd, "door open") == 0) {
            servo_set_angle(90);
            pthread_mutex_lock(&g_state.lock);
            g_state.access_pass = 1;
            pthread_mutex_unlock(&g_state.lock);
            report_status_now();
            printf("仪器舱门已开锁\n");
        }
        /* door close：同步舵机和共享门禁状态并立即上报。 */
        else if(strcmp(cmd, "door close") == 0) {
            servo_set_angle(0);
            pthread_mutex_lock(&g_state.lock);
            g_state.access_pass = 0;
            pthread_mutex_unlock(&g_state.lock);
            report_status_now();
            printf("仪器舱门已闭锁\n");
        }
        /* 蜂鸣器测试命令直接调用硬件接口。 */
        else if(strcmp(cmd, "beep on") == 0) {
            beep_on();
            printf("蜂鸣器开启\n");
        }
        /* 蜂鸣器测试命令直接调用硬件接口。 */
        else if(strcmp(cmd, "beep off") == 0) {
            beep_off();
            printf("蜂鸣器关闭\n");
        }
        /* alarm clear：清除超时报警和计时并立即上报。 */
        else if(strcmp(cmd, "alarm clear") == 0) {
            pthread_mutex_lock(&g_state.lock);
            g_state.fatigue_alarm = 0;
            g_state.door_open_timer = 0;
            pthread_mutex_unlock(&g_state.lock);
            beep_off();
            report_status_now();
            printf("已手动清除超时报警\n");
        }
        /* logout：重置认证与门禁相关状态，恢复初始开锁显示界面。 */
        else if(strcmp(cmd, "logout") == 0) {
            pthread_mutex_lock(&g_state.lock);
            g_state.auth_ok = 0;
            g_state.access_pass = 1;
            g_state.fatigue_alarm = 0;
            g_state.door_open_timer = 0;
            g_state.auth_wait_timer = 0;
            g_state.auth_wait_done = 0;
            g_state.rock_unlock_allowed = 0;
            memset(g_state.auth_pwd, 0, sizeof(g_state.auth_pwd));
            pthread_mutex_unlock(&g_state.lock);
            servo_set_angle(90); // 注销后回到初始开锁状态
            beep_off();
            report_status_now();
            disp_clear_all();
            printf("已注销认证，回到刷卡界面\n");
        }
        /* exit/quit：置退出标志并跳出命令循环。 */
        else if(strcmp(cmd, "exit") == 0 || strcmp(cmd, "quit") == 0) {
            g_exit_flag = 1;
            break;
        }
        /* 空命令不提示；其他文本按未知命令处理。 */
        else if(strlen(cmd) > 0) {
            printf("未知命令，输入 help 查看帮助\n");
        }
    }

    /* 资源清理：先通知退出并等待全部线程结束，再断开设备和销毁互斥锁。 */
    g_exit_flag = 1;
    pthread_join(t_report, NULL);
    pthread_join(t_access, NULL);
    pthread_join(t_recv, NULL);
    pthread_join(t_light, NULL);
    pthread_join(t_lock_timer, NULL);
    pthread_join(t_disp, NULL);
    pthread_join(t_led, NULL);

    net_disconnect();
    rfid_deinit();
    key_disp_deinit(g_key_fd, g_disp_fd);
    servo_deinit();
    beep_deinit();
    light_electric_deinit();
    rgb_led_deinit();
    pthread_mutex_destroy(&g_state.lock);
    printf("程序已退出\n");
    return 0;
}
