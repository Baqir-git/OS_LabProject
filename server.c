#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <pthread.h>
#include <stdbool.h>
#include <signal.h>
#include <sys/stat.h> // For mkdir and file stats
#include <dirent.h>   // For directory listing
#include <errno.h>    // For error handling

#include "common.h"

#define THREAD_POOL_SIZE 8
#define USER_FILE "users.dat"
#define FILE_ROOT_DIR "./user_files" // Base directory for all files

// --- Robust Socket I/O Helpers (NEW)
// Loops to ensure all 'len' bytes from 'buf' are sent
ssize_t send_all(int sockfd, const void *buf, size_t len, int flags)
{
    size_t total = 0;       // How many bytes we've sent
    size_t bytesleft = len; // How many we have left to send
    ssize_t n;

    while (total < len)
    {
        n = send(sockfd, (const char *)buf + total, bytesleft, flags);
        if (n == -1)
        {
            break;
        } // Error or disconnection
        total += n;
        bytesleft -= n;
    }
    return n == -1 ? -1 : (ssize_t)total; // Return -1 on error, or total sent
}

// Loops to ensure all 'len' bytes are received into 'buf'
ssize_t recv_all(int sockfd, void *buf, size_t len, int flags)
{
    size_t total = 0;       // How many bytes we've received
    size_t bytesleft = len; // How many we have left to receive
    ssize_t n;

    while (total < len)
    {
        n = recv(sockfd, (char *)buf + total, bytesleft, flags);
        if (n <= 0)
        {
            break;
        } // Error (n=-1) or connection closed (n=0)
        total += n;
        bytesleft -= n;
    }
    return n <= 0 ? n : (ssize_t)total; // Return <= 0 on error/disconnect, or total received
}

// --- Thread Pool Structures ---

// Node for the linked list job queue (Job Node Definition)
typedef struct job
{
    int client_socket; // Use int for the file descriptor directly
    struct job *next;
} job_t;

// The thread pool structure
typedef struct
{
    job_t *head;
    job_t *tail;
    pthread_mutex_t lock;
    pthread_cond_t notify;
    int count;
    int shutdown;
    pthread_t *threads;
} thread_pool_t;

thread_pool_t pool;

// --- Function Prototypes
void init_pool(int num_threads);
void destroy_pool();
void enqueue_job(int client_socket);
int dequeue_job();
void *worker_thread(void *arg);
void handle_client_session(int client_socket);
void send_response(int client_socket, ResponseType type, const char *msg);
bool authenticate_user(const char *username, const char *password);
bool register_user(const char *username, const char *password);

// --- File Management Handlers ---
char *get_user_path(const char *username, const char *filename, char *buffer, size_t buf_size);
void create_user_dir(const char *username);
void handle_list_files(int client_socket, const char *username);
void handle_upload_file(int client_socket, const char *username, const RequestMessage *req);
void handle_download_file(int client_socket, const char *username, const RequestMessage *req);
void handle_delete_file(int client_socket, const char *username, const RequestMessage *req); // <<< ADD THIS

// --- File Management Implementation ---

// Generates the full, safe path for a user's file or directory
char *get_user_path(const char *username, const char *filename, char *buffer, size_t buf_size)
{
    // Construct the path: ./user_files/username/filename
    if (filename && filename[0] != '\0')
    {
        snprintf(buffer, buf_size, "%s/%s/%s", FILE_ROOT_DIR, username, filename);
    }
    else
    {
        snprintf(buffer, buf_size, "%s/%s", FILE_ROOT_DIR, username);
    }
    return buffer;
}

// Creates the user's root directory if it doesn't exist
void create_user_dir(const char *username)
{
    char user_dir[MAX_BUFFER_SIZE];
    get_user_path(username, NULL, user_dir, MAX_BUFFER_SIZE);

    // Create the base root dir if it doesn't exist
    mkdir(FILE_ROOT_DIR, 0777);

    // Create the user-specific directory
    if (mkdir(user_dir, 0777) == 0)
    {
        printf("Created directory for user: %s\n", username);
    }
}

void handle_list_files(int client_socket, const char *username)
{
    char user_dir[MAX_BUFFER_SIZE];
    get_user_path(username, NULL, user_dir, MAX_BUFFER_SIZE);

    DIR *d = opendir(user_dir);
    struct dirent *dir;
    char file_list[MAX_BUFFER_SIZE] = {0};

    if (!d)
    {
        // Directory may not exist, which is fine if user just signed up
        send_response(client_socket, RES_OK, "No files found.");
        return;
    }

    // Build a semicolon-separated list of files
    while ((dir = readdir(d)) != NULL)
    {
        // Skip . and ..
        if (strcmp(dir->d_name, ".") != 0 && strcmp(dir->d_name, "..") != 0)
        {
            // Check for buffer overflow before appending
            if (strlen(file_list) + strlen(dir->d_name) + 2 < MAX_BUFFER_SIZE)
            {
                strncat(file_list, dir->d_name, MAX_BUFFER_SIZE - strlen(file_list) - 2);
                strncat(file_list, ";", MAX_BUFFER_SIZE - strlen(file_list) - 1);
            }
            else
            {
                fprintf(stderr, "File list truncated for user %s\n", username);
                break; // Stop listing if buffer is full
            }
        }
    }
    closedir(d);

    if (strlen(file_list) > 0)
    {
        // Remove trailing semicolon
        file_list[strlen(file_list) - 1] = '\0';
        send_response(client_socket, RES_LIST_START, file_list);
    }
    else
    {
        send_response(client_socket, RES_OK, "No files found.");
    }
}

void handle_upload_file(int client_socket, const char *username, const RequestMessage *req)
{
    if (req->filename[0] == '\0' || req->file_size < 0)
    {
        send_response(client_socket, RES_ERROR, "Invalid upload metadata.");
        return;
    }

    char full_path[MAX_BUFFER_SIZE];
    get_user_path(username, req->filename, full_path, MAX_BUFFER_SIZE);

    // 1. Send confirmation that server is ready to receive
    send_response(client_socket, RES_READY_TO_RECEIVE, "Ready to receive file data.");

    FILE *fp = fopen(full_path, "wb");
    if (!fp)
    {
        // Must send a response *after* trying to open file if the open fails
        send_response(client_socket, RES_ERROR, "Server failed to open file for writing.");
        return;
    }

    char buffer[FILE_CHUNK_SIZE];
    long remaining_bytes = req->file_size;
    ssize_t bytes_received;

    // 2. Loop to receive file data
    while (remaining_bytes > 0)
    {
        size_t bytes_to_receive = (remaining_bytes < FILE_CHUNK_SIZE) ? remaining_bytes : FILE_CHUNK_SIZE;

        // FIX: Use recv_all to ensure we get the full expected chunk
        bytes_received = recv_all(client_socket, buffer, bytes_to_receive, 0);

        if (bytes_received <= 0) // Includes error (-1) and unexpected client disconnect (0)
        {
            perror("Error or client disconnected during upload (recv_all failed)");
            fclose(fp);
            remove(full_path); // Clean up partial file
            return;
        }

        if (fwrite(buffer, 1, bytes_received, fp) != bytes_received)
        {
            perror("Error writing to file on server");
            fclose(fp);
            remove(full_path);
            return;
        }

        remaining_bytes -= bytes_received;
    }

    fclose(fp);
    send_response(client_socket, RES_OK, "File uploaded successfully.");
}

void handle_download_file(int client_socket, const char *username, const RequestMessage *req)
{
    if (req->filename[0] == '\0')
    {
        send_response(client_socket, RES_ERROR, "No filename specified for download.");
        return;
    }

    char full_path[MAX_BUFFER_SIZE];
    get_user_path(username, req->filename, full_path, MAX_BUFFER_SIZE);

    FILE *fp = fopen(full_path, "rb");
    if (!fp)
    {
        send_response(client_socket, RES_FILE_NOT_FOUND, "File not found on server.");
        return;
    }

    // Get file size
    struct stat file_stat;
    if (stat(full_path, &file_stat) < 0)
    {
        fclose(fp);
        send_response(client_socket, RES_ERROR, "Failed to get file size.");
        return;
    }
    long file_size = file_stat.st_size;

    // 1. Send metadata (file size) to client
    char metadata_msg[MAX_BUFFER_SIZE];
    snprintf(metadata_msg, MAX_BUFFER_SIZE, "%ld", file_size);
    send_response(client_socket, RES_FILE_SIZE, metadata_msg);
    // No ACK is implemented, proceed with transfer.

    // 2. Loop to send file data
    char buffer[FILE_CHUNK_SIZE];
    size_t bytes_read;
    long total_sent = 0;

    while ((bytes_read = fread(buffer, 1, FILE_CHUNK_SIZE, fp)) > 0)
    {
        // FIX: Use send_all to guarantee the entire chunk is sent
        ssize_t bytes_sent = send_all(client_socket, buffer, bytes_read, 0);

        if (bytes_sent == -1)
        {
            perror("Error sending file data (send_all failed)");
            fclose(fp);
            return;
        }

        // This is safe because send_all is used, so bytes_sent should equal bytes_read
        total_sent += bytes_sent;
    }

    fclose(fp);
    printf("[Session %d] Successfully sent %ld bytes for file %s.\n", client_socket, total_sent, req->filename);
    // Server does not send a final success response as the client is actively receiving data.
}

void handle_delete_file(int client_socket, const char *username, const RequestMessage *req)
{
    if (req->filename[0] == '\0')
    {
        send_response(client_socket, RES_ERROR, "No filename specified for deletion.");
        return;
    }

    char full_path[MAX_BUFFER_SIZE];
    get_user_path(username, req->filename, full_path, MAX_BUFFER_SIZE);

    if (remove(full_path) == 0)
    {
        printf("[Session %d] Successfully deleted file %s for user %s.\n", client_socket, req->filename, username);
        send_response(client_socket, RES_OK, "File deleted successfully.");
    }
    else
    {
        // Check for specific error to give a better response
        if (errno == ENOENT)
        {
            send_response(client_socket, RES_FILE_NOT_FOUND, "File not found on server.");
        }
        else
        {
            perror("Error deleting file on server");
            send_response(client_socket, RES_ERROR, "Failed to delete file.");
        }
    }
}

// --- Thread Pool Implementation (unchanged from previous fix) ---

void init_pool(int num_threads)
{
    memset(&pool, 0, sizeof(thread_pool_t));

    pthread_mutex_init(&pool.lock, NULL);
    pthread_cond_init(&pool.notify, NULL);

    pool.threads = (pthread_t *)malloc(sizeof(pthread_t) * num_threads);
    if (!pool.threads)
    {
        perror("malloc threads");
        exit(EXIT_FAILURE);
    }

    pool.shutdown = 0;

    printf("Starting %d worker threads...\n", num_threads);
    for (int i = 0; i < num_threads; i++)
    {
        // Pass thread ID as argument for logging
        if (pthread_create(&pool.threads[i], NULL, worker_thread, (void *)(long)i) != 0)
        {
            perror("pthread_create");
        }
    }
    // Create the root directory if it doesn't exist
    mkdir(FILE_ROOT_DIR, 0777);
}

void destroy_pool()
{
    pthread_mutex_lock(&pool.lock);
    pool.shutdown = 1;
    pthread_cond_broadcast(&pool.notify);
    pthread_mutex_unlock(&pool.lock);

    for (int i = 0; i < THREAD_POOL_SIZE; i++)
    {
        pthread_join(pool.threads[i], NULL);
    }

    free(pool.threads);
    pthread_mutex_destroy(&pool.lock);
    pthread_cond_destroy(&pool.notify);

    job_t *job = pool.head;
    job_t *tmp;
    while (job)
    {
        tmp = job;
        job = job->next;
        free(tmp);
    }
    printf("Thread pool destroyed.\n");
}

void enqueue_job(int client_socket)
{
    job_t *new_job = (job_t *)malloc(sizeof(job_t));
    if (!new_job)
    {
        perror("malloc job");
        close(client_socket);
        return;
    }
    new_job->client_socket = client_socket;
    new_job->next = NULL;

    pthread_mutex_lock(&pool.lock);

    if (pool.tail)
    {
        pool.tail->next = new_job;
    }
    else
    {
        pool.head = new_job;
    }
    pool.tail = new_job;
    pool.count++;

    printf("Job enqueued (socket %d). Queue size: %d\n", client_socket, pool.count);
    pthread_cond_signal(&pool.notify);

    pthread_mutex_unlock(&pool.lock);
}

int dequeue_job()
{
    int client_socket = -1;

    pthread_mutex_lock(&pool.lock);

    while (pool.count == 0 && !pool.shutdown)
    {
        pthread_cond_wait(&pool.notify, &pool.lock);
    }

    if (pool.shutdown)
    {
        pthread_mutex_unlock(&pool.lock);
        return -1;
    }

    job_t *job = pool.head;
    if (job)
    {
        client_socket = job->client_socket;
        pool.head = job->next;
        if (pool.head == NULL)
        {
            pool.tail = NULL;
        }
        pool.count--;
        free(job);
    }

    pthread_mutex_unlock(&pool.lock);
    return client_socket;
}

// --- Worker Thread & Session Handling ---

void send_response(int client_socket, ResponseType type, const char *msg)
{
    char buffer[MAX_BUFFER_SIZE];
    // FIX: Using snprintf to ensure we don't overflow the local buffer
    size_t len = snprintf(buffer, MAX_BUFFER_SIZE, "%d:%s", (int)type, msg);
    // FIX: Use send_all to guarantee the entire response is sent
    send_all(client_socket, buffer, len, 0);
}

// Simple file-based user management
bool register_user(const char *username, const char *password)
{
    FILE *fp = fopen(USER_FILE, "rb");
    User u;

    if (fp)
    {
        while (fread(&u, sizeof(User), 1, fp))
        {
            if (strcmp(u.username, username) == 0)
            {
                fclose(fp);
                return false;
            }
        }
        fclose(fp);
    }

    fp = fopen(USER_FILE, "ab");
    if (!fp)
    {
        perror("fopen users.dat for append");
        return false;
    }

    strncpy(u.username, username, MAX_USERNAME_LEN - 1);
    strncpy(u.password, password, MAX_PASSWORD_LEN - 1);
    u.username[MAX_USERNAME_LEN - 1] = '\0';
    u.password[MAX_PASSWORD_LEN - 1] = '\0';

    fwrite(&u, sizeof(User), 1, fp);
    fclose(fp);

    // Create the user's file directory upon successful signup
    create_user_dir(username);

    return true;
}

bool authenticate_user(const char *username, const char *password)
{
    FILE *fp = fopen(USER_FILE, "rb");
    if (!fp)
    {
        return false;
    }

    User u;
    bool found = false;

    while (fread(&u, sizeof(User), 1, fp))
    {
        if (strcmp(u.username, username) == 0 && strcmp(u.password, password) == 0)
        {
            found = true;
            break;
        }
    }

    fclose(fp);
    return found;
}

// Handles the client session loop
void handle_client_session(int client_socket)
{
    RequestMessage req;
    ssize_t bytes_received;
    bool session_active = true;

    while (session_active)
    {
        // FIX: Use recv_all to guarantee receipt of the fixed-size RequestMessage
        bytes_received = recv_all(client_socket, &req, sizeof(RequestMessage), 0);

        if (bytes_received <= 0)
        {
            if (bytes_received == 0)
            {
                printf("[Session %d] Client gracefully disconnected.\n", client_socket);
            }
            else
            {
                perror("[Session] Recv error");
            }
            session_active = false;
            break;
        }

        // Ensure the received size is correct (safety check)
        if ((size_t)bytes_received != sizeof(RequestMessage))
        {
            fprintf(stderr, "[Session %d] Protocol error: partial RequestMessage received.\n", client_socket);
            send_response(client_socket, RES_ERROR, "Protocol error: request incomplete.");
            session_active = false;
            break;
        }

        printf("[Session %d] Received command %d from %s\n", client_socket, (int)req.command, req.username);

        // Process the command
        switch (req.command)
        {
        case CMD_LOGIN:
            if (authenticate_user(req.username, req.password))
            {
                send_response(client_socket, RES_OK, "Login successful. Welcome!");
            }
            else
            {
                send_response(client_socket, RES_AUTH_FAIL, "Invalid username or password.");
            }
            break;

        case CMD_SIGNUP:
            if (register_user(req.username, req.password))
            {
                send_response(client_socket, RES_OK, "Registration successful. You can now log in.");
            }
            else
            {
                send_response(client_socket, RES_ALREADY_EXISTS, "User already exists.");
            }
            break;

        case CMD_EXIT:
            send_response(client_socket, RES_OK, "Client disconnected.");
            session_active = false;
            break;

        case CMD_LIST:
            handle_list_files(client_socket, req.username);
            break;

        case CMD_UPLOAD:
            handle_upload_file(client_socket, req.username, &req);
            break;

        case CMD_DOWNLOAD:
            handle_download_file(client_socket, req.username, &req);
            break;

        case CMD_DELETE: // <<< ADD THIS CASE
            handle_delete_file(client_socket, req.username, &req);
            break;

        default:
            send_response(client_socket, RES_ERROR, "Unknown command.");
            break;
        }
    }
}

void *worker_thread(void *arg)
{
    long thread_id = (long)arg;

    while (1)
    {
        int client_socket = dequeue_job();

        if (client_socket == -1)
        {
            break; // Pool shutting down
        }

        printf("[Worker %ld] Starting session for socket %d\n", thread_id, client_socket);

        handle_client_session(client_socket);

        close(client_socket);
        printf("[Worker %ld] Session ended and socket %d closed.\n", thread_id, client_socket);
    }

    return NULL;
}

// --- Main Server Loop ---

volatile sig_atomic_t running = 1;

void sigint_handler(int signum)
{
    printf("\nSIGINT received. Shutting down...\n");
    running = 0;
}

int main(int argc, char *argv[])
{
    int server_fd, new_socket;
    struct sockaddr_in address;
    int addrlen = sizeof(address);
    int opt = 1;

    signal(SIGINT, sigint_handler);

    // 1. Initialize Thread Pool and create root directory
    init_pool(THREAD_POOL_SIZE);

    // 2. Create socket file descriptor
    if ((server_fd = socket(AF_INET, SOCK_STREAM, 0)) == 0)
    {
        perror("socket failed");
        destroy_pool();
        exit(EXIT_FAILURE);
    }

    // 3. Forcefully attach socket to the port 8080
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)))
    {
        perror("setsockopt");
        close(server_fd);
        destroy_pool();
        exit(EXIT_FAILURE);
    }
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(SERVER_PORT);

    // 4. Bind the socket
    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) < 0)
    {
        perror("bind failed");
        close(server_fd);
        destroy_pool();
        exit(EXIT_FAILURE);
    }

    // 5. Listen for incoming connections (max 10 pending)
    if (listen(server_fd, 10) < 0)
    {
        perror("listen");
        close(server_fd);
        destroy_pool();
        exit(EXIT_FAILURE);
    }

    printf("Server listening on port %d. Press CTRL+C to stop.\n", SERVER_PORT);

    // 6. Main Accept Loop
    while (running)
    {
        // Accept waits for a connection. If SIGINT is received, accept might return EINTR
        new_socket = accept(server_fd, (struct sockaddr *)&address, (socklen_t *)&addrlen);

        if (new_socket < 0)
        {
            if (running)
            {
                // Handle interrupted system call due to SIGINT
                if (errno == EINTR)
                {
                    continue;
                }
                perror("accept error");
            }
            continue;
        }

        enqueue_job(new_socket);
    }

    // 7. Cleanup
    close(server_fd);
    destroy_pool();
    printf("Server shut down gracefully.\n");

    return 0;
}