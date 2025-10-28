# Makefile for OS Lab Project
# Builds the project and runs it

CC = gcc
CFLAGS = -Wall -pthread
TARGET = os_lab_project

SRC = main.c worker_pool.c client_pool.c utils.c
OBJ = $(SRC:.c=.o)

all: $(TARGET)

$(TARGET): $(OBJ)
	$(CC) $(CFLAGS) -o $(TARGET) $(OBJ)

run: $(TARGET)
	./$(TARGET)

clean:
	rm -f $(OBJ) $(TARGET)

