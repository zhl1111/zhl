CC = arm-none-linux-gnueabi-gcc
CFLAGS = -Wall -std=gnu99 -lpthread
TARGET = access
SRCS = main.c protocol.c net.c rfid.c key_disp.c servo.c beep.c light_electric.c rgb_led.c

all:
	$(CC) $(SRCS) -o $(TARGET) $(CFLAGS)

clean:
	rm -f $(TARGET) *.o
