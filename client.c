#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <stdbool.h>
#include <sys/stat.h> // For file stats
#include <errno.h>    // For error handling

#include "common.h"

// --- Global state variables
int client_sock = -1;
char current_username[MAX_USERNAME_LEN] = {0};
bool logged_in = false;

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

// --- Function Prototypes
void clear_screen();
void display_main_menu();
void display_logged_in_menu();
int connect_to_server();
void handle_login_signup_input(CommandType cmd);
void handle_list_command();
void handle_upload_command();
void handle_download_command();
void handle_delete_command(); // <<< ADD THIS
void handle_logged_in_action(CommandType cmd);
void clear_input_buffer(); // Moved up for clarity

// --- UI Helpers
void clear_screen()
{
    // Clears the terminal screen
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
    printf("4. Delete File\n"); // <<< CHANGE: Option 4 is now Delete
    printf("5. Logout\n");      // <<< CHANGE: Option 5 is now Logout
    printf("------------------------------------------\n");
    printf("Enter choice: ");
}

// Clears the input buffer to prevent issues with subsequent scanf/getchar calls
void clear_input_buffer()
{
    int c;
    while ((c = getchar()) != '\n' && c != EOF)
        ;
}

// --- Network & Protocol
int connect_to_server()
{
    struct sockaddr_in serv_addr;

    // Create socket
    client_sock = socket(AF_INET, SOCK_STREAM, 0);
    if (client_sock < 0)
    {
        perror("Socket creation error");
        return -1;
    }

    // Set server address details
    serv_addr.sin_family = AF_INET;
    serv_addr.sin_port = htons(SERVER_PORT);

    if (inet_pton(AF_INET, SERVER_IP, &serv_addr.sin_addr) <= 0)
    {
        fprintf(stderr, "Invalid address/ Address not supported\n");
        close(client_sock);
        client_sock = -1;
        return -1;
    }

    // Connect to the server
    if (connect(client_sock, (struct sockaddr *)&serv_addr, sizeof(serv_addr)) < 0)
    {
        perror("Connection Failed");
        close(client_sock);
        client_sock = -1;
        return -1;
    }

    return 0;
}

// Generic function to send a RequestMessage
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

    // FIX: Use send_all for reliable transfer of the fixed-size RequestMessage
    if (send_all(client_sock, &req, sizeof(RequestMessage), 0) == -1)
    {
        perror("Request message send failed");
    }
}

// Generic function to receive and parse a server response
int receive_response(char *message_out, size_t max_msg_size)
{
    // The server sends a variable-length string response (e.g., "200:Message").
    // We stick to simple recv since the maximum response length is small (MAX_BUFFER_SIZE).
    char response_buffer[MAX_BUFFER_SIZE];
    ssize_t bytes_read = recv(client_sock, response_buffer, MAX_BUFFER_SIZE - 1, 0);

    if (bytes_read <= 0)
    {
        fprintf(stderr, "\nServer disconnected or error during response.\n");
        // Clear state on disconnection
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

        // Copy the message part to the output buffer
        strncpy(message_out, message_start, max_msg_size - 1);
        message_out[max_msg_size - 1] = '\0';
    }
    else
    {
        code = RES_ERROR;
        // In case the response is not in the expected format (e.g. "CODE:MSG")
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

    // Update client state based on response
    if (code == RES_OK && cmd == CMD_LOGIN)
    {
        logged_in = true;
        strncpy(current_username, username, MAX_USERNAME_LEN);
        current_username[MAX_USERNAME_LEN - 1] = '\0';
    }

    printf("\nPress Enter to return to main menu...");
    getchar();
}

// --- File Management Handlers ---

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
        // FIX: The server sends a ';' separated list which could potentially be split
        // across network calls if the buffer was larger. Since MAX_BUFFER_SIZE is
        // 1024, this relies on the server sending the list in one message, which is
        // a limitation of this list implementation but acceptable for small lists.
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
        printf("%s\n", response_msg); // e.g., "No files found."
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

    // 1. Use fgets for safe input (handles spaces in file paths)
    if (fgets(local_filename, MAX_FILENAME_LEN, stdin) == NULL)
    {
        printf("\nInput reading error.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }

    // Remove the newline character added by fgets
    size_t len = strlen(local_filename);
    if (len > 0 && local_filename[len - 1] == '\n')
    {
        local_filename[len - 1] = '\0';
        len--;
    }

    // Check if input was empty after trimming
    if (len == 0)
    {
        printf("\nFile path cannot be empty.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }

    // 2. Get local file size
    struct stat file_stat;
    if (stat(local_filename, &file_stat) < 0)
    {
        printf("Error: Local file '%s' not found or inaccessible. (%s)\n", local_filename, strerror(errno));
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }
    long file_size = file_stat.st_size;

    // 3. Extract only the base filename for the server
    char *base_filename = local_filename;
    char *last_slash = strrchr(local_filename, '/');

    // If a path separator is found, move the pointer past it to get the filename
    if (last_slash)
    {
        base_filename = last_slash + 1;
    }

    // 4. Send upload request with metadata (using the extracted base filename)
    send_request(CMD_UPLOAD, current_username, "", base_filename, file_size);
    int code = receive_response(response_msg, MAX_BUFFER_SIZE);

    if (code != RES_READY_TO_RECEIVE)
    {
        printf("Server Error (%d): %s\n", code, response_msg);
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }

    // 5. Open file and start transfer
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
        // FIX: Use send_all to guarantee the entire chunk is sent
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

    // 6. Wait for final server confirmation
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

    // Use fgets for safe input
    if (fgets(remote_filename, MAX_FILENAME_LEN, stdin) == NULL)
    {
        printf("\nInput reading error.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }

    // Remove the newline character added by fgets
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

    char local_path[MAX_FILENAME_LEN + 10]; // To save locally with prefix
    snprintf(local_path, sizeof(local_path), "download_%s", remote_filename);

    // 1. Send download request (metadata request)
    send_request(CMD_DOWNLOAD, current_username, "", remote_filename, 0);
    int code = receive_response(response_msg, MAX_BUFFER_SIZE);

    if (code != RES_FILE_SIZE)
    {
        printf("Server Error (%d): %s\n", code, response_msg);
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }

    // Parse file size from response message
    long file_size = atol(response_msg);
    printf("File found (%ld bytes). Starting download to local file: %s\n", file_size, local_path);

    // 2. Open local file for writing
    FILE *fp = fopen(local_path, "wb");
    if (!fp)
    {
        printf("Client Error: Failed to open local file for writing.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }

    // 3. Loop to receive file data
    char buffer[FILE_CHUNK_SIZE];
    long remaining_bytes = file_size;
    ssize_t bytes_received;
    long total_received = 0;

    while (remaining_bytes > 0)
    {
        size_t bytes_to_receive = (remaining_bytes < FILE_CHUNK_SIZE) ? remaining_bytes : FILE_CHUNK_SIZE;

        // FIX: Use recv_all to ensure we get the full expected chunk
        bytes_received = recv_all(client_sock, buffer, bytes_to_receive, 0);

        if (bytes_received <= 0)
        {
            perror("Error or server disconnected during download (recv_all failed)");
            fclose(fp);
            remove(local_path); // Clean up partial file on error
            printf("\nPress Enter to continue...");
            getchar();
            return;
        }

        if (fwrite(buffer, 1, bytes_received, fp) != bytes_received)
        {
            perror("Error writing to local file");
            fclose(fp);
            remove(local_path); // Clean up partial file on error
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

    // Use fgets for safe input
    if (fgets(remote_filename, MAX_FILENAME_LEN, stdin) == NULL)
    {
        printf("\nInput reading error.\n");
        printf("\nPress Enter to continue...");
        getchar();
        return;
    }

    // Remove the newline character added by fgets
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

    // 1. Send delete request
    send_request(CMD_DELETE, current_username, "", remote_filename, 0);
    int code = receive_response(response_msg, MAX_BUFFER_SIZE);

    // 2. Display server response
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
    case CMD_DELETE: // <<< ADD THIS CASE
        handle_delete_command();
        break;
    case CMD_EXIT:
        // Logout
        send_request(CMD_EXIT, current_username, "", NULL, 0);
        receive_response(response_msg, MAX_BUFFER_SIZE);
        logged_in = false;
        current_username[0] = '\0';
        printf("\nLogged out. Press Enter to continue...");
        getchar();
        break;
    default:
        // Should not happen
        break;
    }
}

int main()
{
    int choice;

    // Attempt initial connection
    connect_to_server();

    // Main client loop
    while (true)
    {
        if (client_sock == -1)
        {
            printf("Not connected. Attempting reconnect...\n");
            connect_to_server();
            sleep(1); // Wait a moment before trying again
            if (client_sock == -1)
            {
                printf("Connection failed. Check server status.\n");
                sleep(2); // Wait longer before next try
            }
            continue; // Go back to loop start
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
            case 1: // Login
                handle_login_signup_input(CMD_LOGIN);
                break;
            case 2: // Signup
                handle_login_signup_input(CMD_SIGNUP);
                break;
            case 3: // Exit
                // Send exit request only if connected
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
            // Logged In Menu
            display_logged_in_menu();
            if (scanf("%d", &choice) != 1)
            {
                printf("Invalid input. Press Enter to continue...\n");
                clear_input_buffer();
                continue;
            }
            clear_input_buffer();

            switch(choice)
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
            case 4: // <<< CHANGE: Mapped to CMD_DELETE
                handle_logged_in_action(CMD_DELETE);
                break;
            case 5: // <<< CHANGE: Mapped to CMD_EXIT (Logout)
                handle_logged_in_action(CMD_EXIT);
                break; // Logout
            default:
                printf("\nInvalid choice. Press Enter to try again...\n");
                getchar();
            }
        }
    }

    return 0;
}