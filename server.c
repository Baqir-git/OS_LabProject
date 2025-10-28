#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <pthread.h>
#include <stdbool.h>
#include <signal.h>
#include <sys/stat.h>
#include <dirent.h>
#include <errno.h>
#include "common.h"

#define THREAD_POOL_SIZE 8
#define USER_FILE "users.dat"
#define FILE_ROOT_DIR "./user_files"

ssize_t send_all(int sockfd, const void *buf, size_t len, int flags)
{
    size_t total = 0;
    size_t bytesleft = len;
    ssize_t n;
    while (total < len)
    {
        n = send(sockfd, (const char *)buf + total, bytesleft, flags);
        if (n == -1)
            break;
        total += n;
        bytesleft -= n;
    }
    return n == -1 ? -1 : (ssize_t)total;
}

ssize_t recv_all(int sockfd, void *buf, size_t len, int flags)
{
    size_t total = 0;
    size_t bytesleft = len;
    ssize_t n;
    while (total < len)
    {
        n = recv(sockfd, (char *)buf + total, bytesleft, flags);
        if (n <= 0)
            break;
        total += n;
        bytesleft -= n;
    }
    return n <= 0 ? n : (ssize_t)total;
}

typedef struct job
{
    int client_socket;
    struct job *next;
} job_t;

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

void init_pool(int num_threads);
void destroy_pool();
void enqueue_job(int client_socket);
int dequeue_job();
void *worker_thread(void *arg);
void handle_client_session(int client_socket);
void send_response(int client_socket, ResponseType type, const char *msg);
bool authenticate_user(const char *username, const char *password);
bool register_user(const char *username, const char *password);
char *get_user_path(const char *username, const char *filename, char *buffer, size_t buf_size);
void create_user_dir(const char *username);
void handle_list_files(int client_socket, const char *username);
void handle_upload_file(int client_socket, const char *username, const RequestMessage *req);
void handle_download_file(int client_socket, const char *username, const RequestMessage *req);
void handle_delete_file(int client_socket, const char *username, const RequestMessage *req);

char *get_user_path(const char *username, const char *filename, char *buffer, size_t buf_size)
{
    if (filename && filename[0] != '\0')
        snprintf(buffer, buf_size, "%s/%s/%s", FILE_ROOT_DIR, username, filename);
    else
        snprintf(buffer, buf_size, "%s/%s", FILE_ROOT_DIR, username);
    return buffer;
}

void create_user_dir(const char *username)
{
    char user_dir[MAX_BUFFER_SIZE];
    get_user_path(username, NULL, user_dir, MAX_BUFFER_SIZE);
    mkdir(FILE_ROOT_DIR, 0777);
    mkdir(user_dir, 0777);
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
        send_response(client_socket, RES_OK, "No files found.");
        return;
    }
    while ((dir = readdir(d)) != NULL)
    {
        if (strcmp(dir->d_name, ".") != 0 && strcmp(dir->d_name, "..") != 0)
        {
            if (strlen(file_list) + strlen(dir->d_name) + 2 < MAX_BUFFER_SIZE)
            {
                strncat(file_list, dir->d_name, MAX_BUFFER_SIZE - strlen(file_list) - 2);
                strncat(file_list, ";", MAX_BUFFER_SIZE - strlen(file_list) - 1);
            }
            else
                break;
        }
    }
    closedir(d);
    if (strlen(file_list) > 0)
    {
        file_list[strlen(file_list) - 1] = '\0';
        send_response(client_socket, RES_LIST_START, file_list);
    }
    else
        send_response(client_socket, RES_OK, "No files found.");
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
    send_response(client_socket, RES_READY_TO_RECEIVE, "Ready to receive file data.");
    FILE *fp = fopen(full_path, "wb");
    if (!fp)
    {
        send_response(client_socket, RES_ERROR, "Server failed to open file for writing.");
        return;
    }
    char buffer[FILE_CHUNK_SIZE];
    long remaining_bytes = req->file_size;
    ssize_t bytes_received;
    while (remaining_bytes > 0)
    {
        size_t bytes_to_receive = (remaining_bytes < FILE_CHUNK_SIZE) ? remaining_bytes : FILE_CHUNK_SIZE;
        bytes_received = recv_all(client_socket, buffer, bytes_to_receive, 0);
        if (bytes_received <= 0)
        {
            perror("Error or client disconnected during upload");
            fclose(fp);
            remove(full_path);
            return;
        }
        if (fwrite(buffer, 1, bytes_received, fp) != bytes_received)
        {
            perror("Error writing file");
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
    struct stat file_stat;
    if (stat(full_path, &file_stat) < 0)
    {
        fclose(fp);
        send_response(client_socket, RES_ERROR, "Failed to get file size.");
        return;
    }
    long file_size = file_stat.st_size;
    char metadata_msg[MAX_BUFFER_SIZE];
    snprintf(metadata_msg, MAX_BUFFER_SIZE, "%ld", file_size);
    send_response(client_socket, RES_FILE_SIZE, metadata_msg);
    char buffer[FILE_CHUNK_SIZE];
    size_t bytes_read;
    long total_sent = 0;
    while ((bytes_read = fread(buffer, 1, FILE_CHUNK_SIZE, fp)) > 0)
    {
        ssize_t bytes_sent = send_all(client_socket, buffer, bytes_read, 0);
        if (bytes_sent == -1)
        {
            perror("Error sending file");
            fclose(fp);
            return;
        }
        total_sent += bytes_sent;
    }
    fclose(fp);
    printf("[Session %d] Sent %ld bytes for %s.\n", client_socket, total_sent, req->filename);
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
        printf("[Session %d] Deleted %s for %s.\n", client_socket, req->filename, username);
        send_response(client_socket, RES_OK, "File deleted successfully.");
    }
    else
    {
        if (errno == ENOENT)
            send_response(client_socket, RES_FILE_NOT_FOUND, "File not found on server.");
        else
        {
            perror("Error deleting file");
            send_response(client_socket, RES_ERROR, "Failed to delete file.");
        }
    }
}

void init_pool(int num_threads)
{
    memset(&pool, 0, sizeof(thread_pool_t));
    pthread_mutex_init(&pool.lock, NULL);
    pthread_cond_init(&pool.notify, NULL);
    pool.threads = (pthread_t *)malloc(sizeof(pthread_t) * num_threads);
    pool.shutdown = 0;
    for (int i = 0; i < num_threads; i++)
        pthread_create(&pool.threads[i], NULL, worker_thread, (void *)(long)i);
    mkdir(FILE_ROOT_DIR, 0777);
}

void destroy_pool()
{
    pthread_mutex_lock(&pool.lock);
    pool.shutdown = 1;
    pthread_cond_broadcast(&pool.notify);
    pthread_mutex_unlock(&pool.lock);
    for (int i = 0; i < THREAD_POOL_SIZE; i++)
        pthread_join(pool.threads[i], NULL);
    free(pool.threads);
    pthread_mutex_destroy(&pool.lock);
    pthread_cond_destroy(&pool.notify);
    job_t *job = pool.head, *tmp;
    while (job)
    {
        tmp = job;
        job = job->next;
        free(tmp);
    }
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
        pool.tail->next = new_job;
    else
        pool.head = new_job;
    pool.tail = new_job;
    pool.count++;
    pthread_cond_signal(&pool.notify);
    pthread_mutex_unlock(&pool.lock);
}

int dequeue_job()
{
    int client_socket = -1;
    pthread_mutex_lock(&pool.lock);
    while (pool.count == 0 && !pool.shutdown)
        pthread_cond_wait(&pool.notify, &pool.lock);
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
            pool.tail = NULL;
        pool.count--;
        free(job);
    }
    pthread_mutex_unlock(&pool.lock);
    return client_socket;
}

void send_response(int client_socket, ResponseType type, const char *msg)
{
    char buffer[MAX_BUFFER_SIZE];
    size_t len = snprintf(buffer, MAX_BUFFER_SIZE, "%d:%s", (int)type, msg);
    send_all(client_socket, buffer, len, 0);
}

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
        return false;
    strncpy(u.username, username, MAX_USERNAME_LEN - 1);
    strncpy(u.password, password, MAX_PASSWORD_LEN - 1);
    u.username[MAX_USERNAME_LEN - 1] = '\0';
    u.password[MAX_PASSWORD_LEN - 1] = '\0';
    fwrite(&u, sizeof(User), 1, fp);
    fclose(fp);
    create_user_dir(username);
    return true;
}

bool authenticate_user(const char *username, const char *password)
{
    FILE *fp = fopen(USER_FILE, "rb");
    if (!fp)
        return false;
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

void handle_client_session(int client_socket)
{
    RequestMessage req;
    ssize_t bytes_received;
    bool session_active = true;
    while (session_active)
    {
        bytes_received = recv_all(client_socket, &req, sizeof(RequestMessage), 0);
        if (bytes_received <= 0)
        {
            session_active = false;
            break;
        }
        if ((size_t)bytes_received != sizeof(RequestMessage))
        {
            send_response(client_socket, RES_ERROR, "Protocol error.");
            session_active = false;
            break;
        }
        switch (req.command)
        {
        case CMD_LOGIN:
            if (authenticate_user(req.username, req.password))
                send_response(client_socket, RES_OK, "Login successful.");
            else
                send_response(client_socket, RES_AUTH_FAIL, "Invalid credentials.");
            break;
        case CMD_SIGNUP:
            if (register_user(req.username, req.password))
                send_response(client_socket, RES_OK, "Registration successful.");
            else
                send_response(client_socket, RES_ALREADY_EXISTS, "User exists.");
            break;
        case CMD_EXIT:
            send_response(client_socket, RES_OK, "Disconnected.");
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
        case CMD_DELETE:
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
            break;
        handle_client_session(client_socket);
        close(client_socket);
    }
    return NULL;
}

volatile sig_atomic_t running = 1;

void sigint_handler(int signum)
{
    running = 0;
}

int main(int argc, char *argv[])
{
    int server_fd, new_socket;
    struct sockaddr_in address;
    int addrlen = sizeof(address);
    int opt = 1;
    signal(SIGINT, sigint_handler);
    init_pool(THREAD_POOL_SIZE);
    if ((server_fd = socket(AF_INET, SOCK_STREAM, 0)) == 0)
    {
        destroy_pool();
        exit(EXIT_FAILURE);
    }
    if (setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt)))
    {
        close(server_fd);
        destroy_pool();
        exit(EXIT_FAILURE);
    }
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(SERVER_PORT);
    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) < 0)
    {
        close(server_fd);
        destroy_pool();
        exit(EXIT_FAILURE);
    }
    if (listen(server_fd, 10) < 0)
    {
        close(server_fd);
        destroy_pool();
        exit(EXIT_FAILURE);
    }
    while (running)
    {
        new_socket = accept(server_fd, (struct sockaddr *)&address, (socklen_t *)&addrlen);
        if (new_socket < 0)
        {
            if (errno == EINTR)
                continue;
            continue;
        }
        enqueue_job(new_socket);
    }
    close(server_fd);
    destroy_pool();
    return 0;
}
