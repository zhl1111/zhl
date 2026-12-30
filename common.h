#ifndef __COMMON_H__
#define __COMMON_H__

/* 标准库与系统接口：提供输入输出、内存、字符串、文件、线程、错误、
 * 信号、网络、输入设备及底层设备控制所需的声明。 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <pthread.h>
#include <errno.h>
#include <signal.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <linux/input.h>
#include <sys/ioctl.h>

/************************ 平台连接参数 ************************/
/* 以下宏描述平台网络端点及终端身份的协议编码。 */
#define SERVER_IP       "120.27.12.200"  // 平台服务器TCP地址
#define SERVER_PORT     15343             // 平台TCP服务端口
#define PHONE_BCD       {0x01,0x36,0x73,0x23,0x95,0x77}  // 终端手机号BCD编码
#define TERM_ID_BCD     {0x00,0x00,0x00,0x00,0x00,0x08}  // 终端编号BCD编码

/************************ JT808协议消息ID ************************/
/* 消息ID用于区分终端应答、心跳、位置、认证及平台下行控制报文。 */
#define MSG_TERMINAL_ACK  0x0001  // 终端通用应答（回复平台下行指令）
#define MSG_HEARTBEAT      0x0002  // 终端心跳报文
#define MSG_LOCATION       0x0200  // 位置信息上报报文
#define MSG_AUTH           0x0066  // 勘探队员身份验证报文
#define MSG_AUTH_ACK       0x8816  // 平台准入认证应答
#define MSG_LOCK_CTRL      0x8817  // 平台舱门锁控制指令
#define MSG_FATIGUE_CMD    0x8818  // 平台疲劳/超时作业控制指令

#define PACKET_BUF_SIZE    1024    // 协议缓冲区最大长度

/************************ ZLG72128 数码管驱动命令 ************************/
/* 以下命令通过ioctl传给ZLG72128驱动；_IOC参数中的魔数用于区分设备。 */
#define ZLG_MAGIC              'F'  // 驱动魔数，用于ioctl命令区分设备
#define ZLG_DISP_STR           _IOC(_IOC_WRITE, ZLG_MAGIC, 2, 0)  // 直接字符串显存写入
#define ZLG_DISP_NUM           _IOC(_IOC_WRITE, ZLG_MAGIC, 3, 0)  // 移位追加兼容接口
#define ZLG_DISP_RESET         _IOC(_IOC_WRITE, ZLG_MAGIC, 9, 0)  // 整屏清零

/* 七段数码管段码表（共阴极）：位为1表示对应段点亮，
 * 宏值用于把数字或字符转换成驱动可写入的段选数据。 */
#define SEG_0    0x3f  // 数字0
#define SEG_1    0x06  // 数字1
#define SEG_2    0x5b  // 数字2
#define SEG_3    0x4f  // 数字3
#define SEG_4    0x66  // 数字4
#define SEG_5    0x6d  // 数字5
#define SEG_6    0x7d  // 数字6
#define SEG_7    0x07  // 数字7
#define SEG_8    0x7f  // 数字8
#define SEG_9    0x6f  // 数字9
#define SEG_A    0x77  // 字母A
#define SEG_b    0x7c  // 字母b
#define SEG_C    0x39  // 字母C
#define SEG_d    0x5e  // 字母d
#define SEG_E    0x79  // 字母E
#define SEG_F    0x71  // 字母F
#define SEG_n    0x54  // 字母n
#define SEG_o    0x5c  // 字母o
#define SEG_P    0x73  // 字母P
#define SEG_NONE 0x00  // 全灭（所有段都不亮）

/************************ 按键键值（对齐原厂驱动） ************************/
#define ZLG_KEY_0     0x03  // 数字0键
#define ZLG_KEY_1     0xf7  // 数字1键
#define ZLG_KEY_2     0xfb  // 数字2键
#define ZLG_KEY_3     0xfd  // 数字3键
#define ZLG_KEY_4     0x14  // 数字4键
#define ZLG_KEY_5     0x13  // 数字5键
#define ZLG_KEY_6     0x12  // 数字6键
#define ZLG_KEY_7     0x0c  // 数字7键
#define ZLG_KEY_8     0x0b  // 数字8键
#define ZLG_KEY_9     0x0a  // 数字9键
#define ZLG_KEY_STAR  0x04  // *功能键（清除/确认）
#define ZLG_KEY_SHARP 0x02  // #功能键（提交）
#define ZLG_KEY_A     0xfe  // A功能键（上一页/自动轮询）
#define ZLG_KEY_B     0x11  // B功能键（下一页）

/************************ PWM蜂鸣器驱动命令 ************************/
/* 蜂鸣器命令的参数方向由_IO或_IOW表达；SET_PRE和SET_CNT通过指针传入整型参数。 */
#define PWM_ON     _IO('K', 0)    // 蜂鸣器开启
#define PWM_OFF    _IO('K', 1)    // 蜂鸣器关闭
#define SET_PRE    _IOW('K', 2, int)  // PWM预分频设置
#define SET_CNT    _IOW('K', 3, int)  // PWM计数值设置（控制频率）

/************************ 舵机驱动命令 ************************/
/* 舵机设备使用独立魔数，角度命令由调用方传入目标角度。 */
#define SERVO_MAGIC      'S'        // 驱动魔数
#define SERVO_SET_ANGLE  _IO(SERVO_MAGIC, 5)  // 设置舵机角度命令

/************************ RGB三色灯驱动命令 ************************/
/* 三色灯命令使用字符型颜色编号；同一编号可用于点亮和熄灭操作。 */
#define LED_MAGIC   'L'                    // 驱动魔数
#define LED_ON      _IOW(LED_MAGIC, 0, int) // 点亮指定颜色灯
#define LED_OFF     _IOW(LED_MAGIC, 1, int) // 熄灭指定颜色灯
#define RED_LED     'r'                    // 红灯编号（字符型，对齐原厂头文件）
#define GREEN_LED   'g'                    // 绿灯编号
#define BLUE_LED    'b'                    // 蓝灯编号

/************************ 数码管轮询页面定义 ************************/
#define DISP_PAGE_CARD    0  // 页面0：队员卡号
#define DISP_PAGE_PWD     1  // 页面1：3位授权码
#define DISP_PAGE_DOOR1   2  // 页面2：仪器舱门（舵机）状态
#define DISP_PAGE_DOOR2   3  // 页面3：岩芯箱锁（光电）状态
#define DISP_PAGE_ALARM   4  // 页面4：报警状态
#define DISP_PAGE_MAX     5  // 总页面数

/************************ 全局运行状态结构体 ************************/
/* 全局运行状态由网络、设备和功能线程共享；共享字段应在lock保护下访问。
 * 各计时器均以调用方约定的周期递增，状态位的具体含义由使用模块约定。 */
typedef struct {
    pthread_mutex_t lock;
    double lat;
    double lon;
    int    alt;
    int    speed;
    int    course;
    int    auth_ok;             // 准入认证状态
    int    access_pass;         // 仪器舱门状态
    int    lock_state;          // 岩芯箱锁状态
    int    fatigue_alarm;       // 疲劳/超时报警状态
    int    net_ok;
    int    disp_page;
    int    auto_disp;
    int    last_key_time;
    unsigned char card_id[4];
    char    auth_pwd[4];        // 保存3位授权码，用于第二页显示
    int     door_open_timer;    // 门开超时计时（秒）
    int     auth_wait_timer;    // 身份认证后等待平台疲劳预警的秒数
    int     auth_wait_done;     // 认证后60秒预警已触发
    int     rock_unlock_allowed;// 平台解除预警后允许光电开岩箱
} GlobalState;


/************************ 全局变量声明 ************************/
extern GlobalState g_state;
extern int g_exit_flag;
extern int g_net_fd;

/************************ 外设接口函数声明 ************************/
/* 外设接口遵循初始化、操作、释放的生命周期；初始化失败后不应继续操作设备。 */
int rfid_init(void);
int rfid_read_card(unsigned char *card_id);
void rfid_deinit(void);

int key_disp_init(int *key_fd, int *disp_fd);
void key_disp_deinit(int key_fd, int disp_fd);

int servo_init(void);
void servo_set_angle(int angle);
void servo_deinit(void);

int beep_init(void);
void beep_on(void);
void beep_off(void);
void beep_deinit(void);

int light_electric_init(void);
int light_electric_read(int *state);
void light_electric_deinit(void);

int rgb_led_init(void);
void rgb_led_set(int r, int g, int b);
void rgb_led_deinit(void);

/************************ 网络接口函数声明 ************************/
/* 网络接口负责连接、断开、发送、接收线程及立即上报；调用方应检查返回值和连接状态。 */
int net_connect(void);
void net_disconnect(void);
int net_send(unsigned char *data, int len);
void *net_recv_thread(void *arg);
void report_status_now(void);

/************************ 协议接口函数声明 ************************/
/* 协议接口使用调用方提供的缓冲区构造报文或解析下行数据；
 * 调用前应保证缓冲区大小足够，解析结果仅在成功时使用。 */
int build_heartbeat(unsigned char *buf);
int build_location(unsigned char *buf);
int build_location_with_time(unsigned char *buf, unsigned char *time_bcd);
int build_auth_packet(unsigned char *buf, unsigned char *card_id, char *pwd_ascii);
int build_terminal_ack(unsigned char *buf, unsigned short ack_seq, unsigned short ack_id, unsigned char result);
int parse_down_packet(unsigned char *buf, int len, unsigned char *res, unsigned short *msgid, unsigned short *seq);

/************************ 功能线程函数声明 ************************/
/* 线程入口参数由创建线程的一方约定；线程应检查退出标志并在结束前释放自身资源。 */
int upload_track_file(char *filename);
void *led_status_thread(void *arg);
void *disp_monitor_thread(void *arg);
void *light_detect_thread(void *arg);
void *lock_timer_thread(void *arg);

#endif
