CC = gcc
CFLAGS = -Wall -Wextra -g -I./include
LDFLAGS = -lGL -lGLU -lglut -lm

TARGET = traffic_controller

SRCS = src/main.c \
       src/common.c \
       src/config.c \
       src/ipc_util.c \
       src/phase_logic.c \
       src/traffic_light.c \
       src/intersection_control.c \
       src/vehicle_detection.c \
       src/pedestrian.c \
       src/emergency.c \
       src/logger.c \
       src/graphics.c

OBJS = $(SRCS:.c=.o)

.PHONY: all clean run

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CC) $(CFLAGS) $^ -o $@ $(LDFLAGS)

%.o: %.c
	$(CC) $(CFLAGS) -c $< -o $@

run: all
	./$(TARGET) config.txt

clean:
	rm -f $(OBJS) $(TARGET) traffic_log.txt

.PHONY: help
help:
	@echo "Available targets:"
	@echo "  make            - Build the executable"
	@echo "  make run        - Build and run the traffic controller"
	@echo "  make clean      - Clean build artifacts"
	@echo "  make help       - Show this help message"
