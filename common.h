#ifndef COMMON_H
#define COMMON_H

#define SERVER_IP "127.0.0.1"
#define SERVER_PORT 8080
#define MAX_BUFFER_SIZE 1024
#define MAX_USERNAME_LEN 32
#define MAX_PASSWORD_LEN 32
#define MAX_FILENAME_LEN 256
#define FILE_CHUNK_SIZE 1024

typedef enum
{
    CMD_EXIT = 0,
    CMD_LOGIN,
    CMD_SIGNUP,
    CMD_LIST,
    CMD_UPLOAD,
    CMD_DOWNLOAD,
    CMD_DELETE
} CommandType;

typedef enum
{
    RES_OK = 200,
    RES_ERROR = 400,
    RES_AUTH_FAIL = 401,
    RES_ALREADY_EXISTS = 409,
    RES_FILE_NOT_FOUND = 404,
    RES_READY_TO_RECEIVE = 201,
    RES_FILE_SIZE = 202,     
    RES_LIST_START = 203  
} ResponseType;
typedef struct
{
    CommandType command;
    char username[MAX_USERNAME_LEN];
    char password[MAX_PASSWORD_LEN];
    char filename[MAX_FILENAME_LEN]; 
    long file_size;            
} RequestMessage;

typedef struct
{
    char username[MAX_USERNAME_LEN];
    char password[MAX_PASSWORD_LEN];
} User;

#endif