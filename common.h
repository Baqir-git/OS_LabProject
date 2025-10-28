#ifndef COMMON_H
#define COMMON_H

#define SERVER_IP "127.0.0.1"
#define SERVER_PORT 8080
#define MAX_BUFFER_SIZE 1024
#define MAX_USERNAME_LEN 32
#define MAX_PASSWORD_LEN 32
#define MAX_FILENAME_LEN 256
#define FILE_CHUNK_SIZE 1024 // Chunk size for file transfer

// Protocol Commands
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

// Protocol Responses
typedef enum
{
    RES_OK = 200,
    RES_ERROR = 400,
    RES_AUTH_FAIL = 401,
    RES_ALREADY_EXISTS = 409,
    RES_FILE_NOT_FOUND = 404,
    RES_READY_TO_RECEIVE = 201, // Server ready to receive file data
    RES_FILE_SIZE = 202,        // Server sending file size for download
    RES_LIST_START = 203        // Server starting to send file list
} ResponseType;

// Generic message structure for initial communication and metadata
typedef struct
{
    CommandType command;
    char username[MAX_USERNAME_LEN];
    char password[MAX_PASSWORD_LEN];
    char filename[MAX_FILENAME_LEN]; // Added for file management commands
    long file_size;                  // Added for upload/download metadata
} RequestMessage;

// Simple user structure for server-side persistence
typedef struct
{
    char username[MAX_USERNAME_LEN];
    char password[MAX_PASSWORD_LEN];
} User;

#endif // COMMON_H