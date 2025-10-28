#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <stdbool.h>
#include <sys/stat.h>
#include <errno.h>
#include "common.h"

int client_sock = -1;
char current_username[MAX_USERNAME_LEN] = {0};
bool logged_in = false;

ssize_t send_all(int sockfd, const void *buf, size_t len, int flags)
{
    size_t total = 0;
    size_t bytesleft = len;
    ssize_t n;
    while (total < len)
    {
        n = send(sockfd, (const char *)buf + total, bytesleft, flags);
        if (n == -1)
        {
            break;
        }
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
        {
            break;
        }
        total += n;
        bytesleft -= n;
    }
    return n <= 0 ? n : (ssize_t)total;
}

void clear_screen();
void display_main_menu();
void display_logged_in_menu();
int connect_to_server();
void handle_login_signup_input(CommandType cmd);
void handle_list_command();
void handle_upload_command();
void handle_download_command();
void handle_delete_command();
void handle_logged_in_action(CommandType cmd);
void clear_input_buffer();

void clear_screen()
{
    system("clear");
}

void display_main_menu()
{
    clear_screen();
    printf("==========================================\n");
    printf("  C FILE MANAGER - Authentication Portal  \n");
    printf("==========================================\n");
    printf("1. Login\n");
    printf("2. Signup\n");
    printf("3. Exit\n");
    printf("------------------------------------------\n");
    printf("Enter choice: ");
}

void display_logged_in_menu()
{
    clear_screen();
    printf("==========================================\n");
    printf("  C FILE MANAGER - Welcome, %s  \n", current_username);
    printf("==========================================\n");
    printf("1. List Files\n");
    printf("2. Upload File\n");
    printf("3. Download File\n");
    printf("4. Delete File\n");
    printf("5. Logout\n");
    printf("------------------------------------------\n");
    printf("Enter choice: ");
}

void clear_input_buffer()
{
    int c;
    while ((c = getchar()) != '\n' && c != EOF)
        ;
}

int connect_to_server()
{
    struct sockaddr_in serv_addr;
    client_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (client_sock < 0)
    {
        perror("Socket creation error");
        return -1;
    }
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons(SERVER_PORT);
    if (inet_pton(AF_INET, SERVER_IP, &serv_addr.sin_addr) <= 0)
    {
        fprintf(stderr, "Invalid address/ Address not supported\n");
        close(client_sock);
        client_sock = -1;
        return -1;
    }
    if (connect(client_sock, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0)
    {
        perror("Connection Failed");
        close(client_sock);
        client_sock = -1;
        return -1;
    }
    return 0;
}

void send_request(CommandType cmd, const char *username, const char *password, const char *filename, long file_size)
{
    if (client_sock == -1)
    {
        fprintf(stderr, "Error: Not connected to server.\n");
        return;
    }
    RequestMessage req;
    memset(&req, 0, sizeof(RequestMessage));
    req.command = cmd;
    strncpy(req.username, username, MAX_USERNAME_LEN - 1);
    strncpy(req.password, password, MAX_PASSWORD_LEN - 1);
    if (filename)
    {
        strncpy(req.filename, filename, MAX_FILENAME_LEN - 1);
    }
    req.file_size = file_size;
    if (send_all(client_sock, &req, sizeof(RequestMessage), 0) == -1)
    {
        perror("Request message send failed");
    }
}

int receive_response(char *message_out, size_t max_msg_size)
{
    char response_buffer[MAX_BUFFER_SIZE];
    ssize_t bytes_read = recv(client_sock, response_buffer, MAX_BUFFER_SIZE - 1, 0);
    if (bytes_read <= 0)
    {
        fprintf(stderr, "\nServer disconnected or error during response.\n");
        if (bytes_read == 0)
        {
            fprintf(stderr, "Connection closed by server.\n");
        }
        else
        {
            perror("recv error");
        }
        close(client_sock);
        client_sock = -1;
        logged_in = false;
        return RES_ERROR;
    }
    response_buffer[bytes_read] = '\0';
    int code;
    char *message_start = strchr(response_buffer, ':');
    if (message_start)
    {
        *message_start = '\0';
        code = atoi(response_buffer);
        message_start++;
        strncpy(message_out, message_start, max_msg_size - 1);
        message_out[max_msg_size - 1] = '\0';
    }
    else
    {
        code = RES_ERROR;
        snprintf(message_out, max_msg_size, "Invalid server response format: %s", response_buffer);
    }
    return code;
}

void handle_login_signup_input(CommandType cmd)
{
    char username[MAX_USERNAME_LEN];
    char password[MAX_PASSWORD_LEN];
    char response_msg[MAX_BUFFER_SIZE];
    clear_screen();
    printf("--- %s ---\n", (cmd == CMD_LOGIN ? "LOGIN" : "SIGNUP"));
    printf("Username (max %d chars): ", MAX_USERNAME_LEN - 1);
    if (scanf("%s", username) != 1)
    {
        clear_input_buffer();
        return;
    }
    printf("Password (max %d chars): ", MAX_PASSWORD_LEN - 1);
    if (scanf("%s", password) != 1)
    {
        clear_input_buffer();
        return;
    }
    clear_input_buffer();
    send_request(cmd, username, password, NULL, 0);
    int code = receive_response(response_msg, MAX_BUFFER_SIZE);
    printf("\nServer Response (%d): %s\n", code, response_msg);
    if (code == RES_OK && cmd == CMD_LOGIN)
    {
        logged_in = true;
        strncpy(current_username, username, MAX_USERNAME_LEN);
        current_username[MAX_USERNAME_LEN - 1] = '\0';
    }
    printf("\nPress Enter to return to main menu...");
    getchar();
}

void handle_list_command()
{
    char response_msg[MAX_BUFFER_SIZE];
    send_request(CMD_LIST, current_username, "", NULL, 0);
    int code = receive_response(response_msg, MAX_BUFFER_SIZE);
    clear_screen();
    printf("==========================================\n");
    printf("  File List for %s\n", current_username);
    printf("==========================================\n");
    if (code == RES_LIST_START)
    {
        printf("Files on Server:\n");
        char *token = strtok(response_msg, ";");
        int count = 0;
        while (token != NULL)
        {
            printf("- %s\n", token);
            token = strtok(NULL, ";");
            count++;
        }
        printf("Total files: %d\n", count);
    }
    else if (code == RES_OK)
    {
        printf("%s\n", response_msg);
    }
    else
    {
        printf("Error (%d): %s\n", code, response_msg);
    }
    printf("\nPress Enter to continue...");
    getchar();
}

void handle_upload_command()
{
    char local_filename[MAX_FILENAME_LEN];
    char response_msg[MAX_BUFFER_SIZE];
    clear_screen();
    printf("--- UPLOAD FILE ---\n");
    printf("Enter local file path/name to upload: ");
    if (fgets(local_filename, MAX_FILENAME_LEN, stdin) == NULL)
    {
        printf("\nInput reading error.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    size_t len = strlen(local_filename);
    if (len > 0 && local_filename[len - 1] == '\n')
    {
        local_filename[len - 1] = '\0';
        len--;
    }
    if (len == 0)
    {
        printf("\nFile path cannot be empty.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    struct stat file_stat;
    if (stat(local_filename, &file_stat) < 0)
    {
        printf("Error: Local file '%s' not found or inaccessible. (%s)\n", local_filename, strerror(errno));
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    long file_size = file_stat.st_size;
    char *base_filename = local_filename;
    char *last_slash = strrchr(local_filename, '/');
    if (last_slash)
    {
        base_filename = last_slash + 1;
    }
    send_request(CMD_UPLOAD, current_username, "", base_filename, file_size);
    int code = receive_response(response_msg, MAX_BUFFER_SIZE);
    if (code != RES_READY_TO_RECEIVE)
    {
        printf("Server Error (%d): %s\n", code, response_msg);
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    FILE *fp = fopen(local_filename, "rb");
    if (!fp)
    {
        printf("Client Error: Failed to open local file for reading.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    char buffer[FILE_CHUNK_SIZE];
    size_t bytes_read;
    long total_sent = 0;
    printf("Starting upload of %s (%ld bytes)...\n", base_filename, file_size);
    while ((bytes_read = fread(buffer, 1, FILE_CHUNK_SIZE, fp)) > 0)
    {
        if (send_all(client_sock, buffer, bytes_read, 0) == -1)
        {
            perror("Transfer failed (send_all failed)");
            fclose(fp);
            printf("\nPress Enter to continue...");
            getchar();
            return;
        }
        total_sent += bytes_read;
        printf("\rProgress: %ld/%ld bytes sent...", total_sent, file_size);
        fflush(stdout);
    }
    fclose(fp);
    printf("\nUpload complete. Waiting for final server confirmation...\n");
    code = receive_response(response_msg, MAX_BUFFER_SIZE);
    printf("Server Confirmation (%d): %s\n", code, response_msg);
    printf("\nPress Enter to continue...");
    getchar();
}

void handle_download_command()
{
    char remote_filename[MAX_FILENAME_LEN];
    char response_msg[MAX_BUFFER_SIZE];
    clear_screen();
    printf("--- DOWNLOAD FILE ---\n");
    printf("Enter filename to download from server: ");
    if (fgets(remote_filename, MAX_FILENAME_LEN, stdin) == NULL)
    {
        printf("\nInput reading error.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    size_t len = strlen(remote_filename);
    if (len > 0 && remote_filename[len - 1] == '\n')
    {
        remote_filename[len - 1] = '\0';
        len--;
    }
    if (len == 0)
    {
        printf("\nFilename cannot be empty.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    char local_path[MAX_FILENAME_LEN + 10];
    snprintf(local_path, sizeof(local_path), "download_%s", remote_filename);
    send_request(CMD_DOWNLOAD, current_username, "", remote_filename, 0);
    int code = receive_response(response_msg, MAX_BUFFER_SIZE);
    if (code != RES_FILE_SIZE)
    {
        printf("Server Error (%d): %s\n", code, response_msg);
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    long file_size = atol(response_msg);
    printf("File found (%ld bytes). Starting download to local file: %s\n", file_size, local_path);
    FILE *fp = fopen(local_path, "wb");
    if (!fp)
    {
        printf("Client Error: Failed to open local file for writing.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    char buffer[FILE_CHUNK_SIZE];
    long remaining_bytes = file_size;
    ssize_t bytes_received;
    long total_received = 0;
    while (remaining_bytes > 0)
    {
        size_t bytes_to_receive = (remaining_bytes < FILE_CHUNK_SIZE) ? remaining_bytes : FILE_CHUNK_SIZE;
        bytes_received = recv_all(client_sock, buffer, bytes_to_receive, 0);
        if (bytes_received <= 0)
        {
            perror("Error or server disconnected during download (recv_all failed)");
            fclose(fp);
            remove(local_path);
            printf("\nPress Enter to continue...");
            getchar();
            return;
        }
        if (fwrite(buffer, 1, bytes_received, fp) != bytes_received)
        {
            perror("Error writing to local file");
            fclose(fp);
            remove(local_path);
            printf("\nPress Enter to continue...");
            getchar();
            return;
        }
        total_received += bytes_received;
        remaining_bytes -= bytes_received;
        printf("\rProgress: %ld/%ld bytes received...", total_received, file_size);
        fflush(stdout);
    }
    fclose(fp);
    printf("\nDownload successful! File saved as %s.\n", local_path);
    printf("\nPress Enter to continue...");
    getchar();
}

void handle_delete_command()
{
    char remote_filename[MAX_FILENAME_LEN];
    char response_msg[MAX_BUFFER_SIZE];
    clear_screen();
    printf("--- DELETE FILE ---\n");
    printf("Enter filename to delete from server: ");
    if (fgets(remote_filename, MAX_FILENAME_LEN, stdin) == NULL)
    {
        printf("\nInput reading error.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    size_t len = strlen(remote_filename);
    if (len > 0 && remote_filename[len - 1] == '\n')
    {
        remote_filename[len - 1] = '\0';
        len--;
    }
    if (len == 0)
    {
        printf("\nFilename cannot be empty.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    send_request(CMD_DELETE, current_username, "", remote_filename, 0);
    int code = receive_response(response_msg, MAX_BUFFER_SIZE);
    printf("\nServer Response (%d): %s\n", code, response_msg);
    printf("\nPress Enter to continue...");
    getchar();
}

void handle_logged_in_action(CommandType cmd)
{
    char response_msg[MAX_BUFFER_SIZE];
    switch (cmd)
    {
    case CMD_LIST:
        handle_list_command();
        break;
    case CMD_UPLOAD:
        handle_upload_command();
        break;
    case CMD_DOWNLOAD:
        handle_download_command();
        break;
    case CMD_DELETE:
        handle_delete_command();
        break;
    case CMD_EXIT:
        send_request(CMD_EXIT, current_username, "", NULL, 0);
        receive_response(response_msg, MAX_BUFFER_SIZE);
        logged_in = false;
        current_username[0] = '\0';
        printf("\nLogged out. Press Enter to continue...");
        getchar();
        break;
    default:
        break;
    }
}

int main()
{
    int choice;
    connect_to_server();
    while (true)
    {
        if (client_sock == -1)
        {
            printf("Not connected. Attempting reconnect...\n");
            connect_to_server();
            sleep(1);
            if (client_sock == -1)
            {
                printf("Connection failed. Check server status.\n");
                sleep(2);
            }
            continue;
        }
        if (!logged_in)
        {
            display_main_menu();
            if (scanf("%d", &choice) != 1)
            {
                printf("Invalid input. Press Enter to continue...\n");
                clear_input_buffer();
                continue;
            }
            clear_input_buffer();
            switch (choice)
            {
            case 1:
                handle_login_signup_input(CMD_LOGIN);
                break;
            case 2:
                handle_login_signup_input(CMD_SIGNUP);
                break;
            case 3:
                if (client_sock != -1)
                {
                    send_request(CMD_EXIT, "", "", NULL, 0);
                }
                printf("Exiting client. Goodbye!\n");
                return 0;
            default:
                printf("\nInvalid choice. Press Enter to try again...\n");
                getchar();
            }
        }
        else
        {
            display_logged_in_menu();
            if (scanf("%d", &choice) != 1)
            {
                printf("Invalid input. Press Enter to continue...\n");
                clear_input_buffer();
                continue;
            }
            clear_input_buffer();
            switch (choice)
            {
            case 1:
                handle_logged_in_action(CMD_LIST);
                break;
            case 2:
                handle_logged_in_action(CMD_UPLOAD);
                break;
            case 3:
                handle_logged_in_action(CMD_DOWNLOAD);
                break;
            case 4:
                handle_logged_in_action(CMD_DELETE);
                break;
            case 5:
                handle_logged_in_action(CMD_EXIT);
                break;
            default:
                printf("\nInvalid choice. Press Enter to try again...\n");
                getchar();
            }
        }
    }
    return 0;
}
