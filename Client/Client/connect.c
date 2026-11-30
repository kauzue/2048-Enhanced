#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include "connect.h"
#include "system.h"

#pragma comment(lib, "Ws2_32.lib")

char SERVER_IP[256] = "";
int SERVER_PORT = 0;

static SOCKET serverSocket = INVALID_SOCKET;
static CRITICAL_SECTION sendLock;

static int lockInitialized = 0;
static int winsockInitialized = 0;

static char connectError[256];

static int sendAll(SOCKET socket, const char* data, int length)
{
    int sent = 0;

    while (sent < length) {
        int result = send(socket, data + sent, length - sent, 0);

        if (result == SOCKET_ERROR || result == 0) {
            printf("[DEBUG] sendAll failed. Error: %d\n", WSAGetLastError());
            fflush(stdout);
            return 0;
        }

        sent += result;
    }

    return 1;
}

static int receiveAll(SOCKET socket, char* data, int length)
{
    int received = 0;

    while (received < length) {
        int result = recv(socket, data + received, length - received, 0);

        if (result == SOCKET_ERROR || result == 0) {
            printf("[DEBUG] receiveAll failed. Error: %d\n", WSAGetLastError());
            fflush(stdout);
            return 0;
        }

        received += result;
    }

    return 1;
}

static int readServerInput(const char* prompt, char* output, size_t size, int numericOnly, int x, int y)
{
    size_t length = 0;
    int key;

    if (output == NULL || size < 2) return 0;

    memset(output, 0, size);

    MoveCursor(x, y);
    printf("\x1b[2K");
    MoveCursor(x, y);
    printf("%s", prompt);
    fflush(stdout);

    while (1) {
        key = _getch();

        if (key == '\r' || key == '\n') {
            output[length] = '\0';
            return length > 0;
        }

        if (key == 27) {
            output[0] = '\0';
            return 0;
        }

        if (key == 8) {
            if (length > 0) {
                output[--length] = '\0';
                printf("\b \b");
                fflush(stdout);
            }
            continue;
        }

        if (key == 0 || key == 224) {
            _getch();
            continue;
        }

        if (key < '0' || key > '9') {
            if (numericOnly || key != '.') continue;
        }

        if (length + 1 >= size) continue;

        output[length++] = (char)key;
        printf("%c", key);
        fflush(stdout);
    }
}

static int readServerAddress(char* ip, size_t ipSize, char* port, size_t portSize)
{
    int result;
    int x, y;

    if (ip == NULL || port == NULL || ipSize < 2 || portSize < 2) return 0;

    getConsoleSize(&x, &y);

    x = (x - 13) / 2 + 2;
    y = (y - 9) / 2 + 4;

    guiSetCursorVisible(1);

    result = readServerInput("서버 IPv4 주소: ", ip, ipSize, 0, x, y);

    if (!result) {
        guiSetCursorVisible(0);
        return 0;
    }

    result = readServerInput("서버 포트 번호: ", port, portSize, 1, x, y);

    guiSetCursorVisible(0);

    return result;
}

int ConnectServer(void)
{
    char portText[32];
    char* endPointer;
    long parsedPort;

    WSADATA data;
    struct sockaddr_in address;

    int result;
    int addressResult;
    int errorCode;

    connectError[0] = '\0';

    if (!readServerAddress(SERVER_IP, sizeof(SERVER_IP), portText, sizeof(portText))) return 0;

    parsedPort = strtol(portText, &endPointer, 10);

    if (endPointer == portText || *endPointer != '\0' || parsedPort < 1 || parsedPort > 65535) {
        snprintf(connectError, sizeof(connectError), "포트 번호는 1~65535 사이의 숫자여야 합니다.");
        return 0;
    }

    SERVER_PORT = (int)parsedPort;

    errorCode = WSAStartup(MAKEWORD(2, 2), &data);

    if (errorCode != 0) {
        snprintf(connectError, sizeof(connectError), "Winsock 초기화에 실패했습니다. 오류 코드: %d", errorCode);
        return 0;
    }

    winsockInitialized = 1;

    serverSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);

    if (serverSocket == INVALID_SOCKET) {
        snprintf(connectError, sizeof(connectError), "소켓 생성에 실패했습니다. 오류 코드: %d", WSAGetLastError());
        DisconnectServer();
        return 0;
    }

    memset(&address, 0, sizeof(address));

    address.sin_family = AF_INET;
    address.sin_port = htons(SERVER_PORT);

    addressResult = InetPtonA(AF_INET, SERVER_IP, &address.sin_addr);

    if (addressResult != 1) {
        if (addressResult == 0) {
            snprintf(connectError, sizeof(connectError), "잘못된 서버 IP 주소입니다: %s", SERVER_IP);
        }
        else {
            snprintf(connectError, sizeof(connectError), "IP 주소 변환에 실패했습니다. 오류 코드: %d", WSAGetLastError());
        }

        DisconnectServer();
        return 0;
    }

    result = connect(serverSocket, (struct sockaddr*)&address, sizeof(address));

    if (result == SOCKET_ERROR) {
        errorCode = WSAGetLastError();
        snprintf(connectError, sizeof(connectError), "서버에 연결할 수 없습니다. IP: %s, PORT: %d, 오류 코드: %d", SERVER_IP, SERVER_PORT, errorCode);
        DisconnectServer();
        return 0;
    }

    InitializeCriticalSection(&sendLock);
    lockInitialized = 1;

    return 1;
}

void DisconnectServer(void)
{
    if (serverSocket != INVALID_SOCKET) {
        shutdown(serverSocket, SD_BOTH);
        closesocket(serverSocket);
        serverSocket = INVALID_SOCKET;
    }

    if (lockInitialized) {
        DeleteCriticalSection(&sendLock);
        lockInitialized = 0;
    }

    if (winsockInitialized) {
        WSACleanup();
        winsockInitialized = 0;
    }

    printf("[DEBUG] DisconnectServer finished.\n");
    fflush(stdout);
}

void ConnectStopReceive(void)
{
    printf("[DEBUG] ConnectStopReceive called.\n");
    fflush(stdout);

    if (serverSocket != INVALID_SOCKET) shutdown(serverSocket, SD_RECEIVE);
}

int ConnectSend(uint8_t type, const uint8_t* data, uint32_t length)
{
    uint32_t frameLength;
    uint32_t networkLength;
    char header[4];
    int result;

    printf("[DEBUG] ConnectSend called. Type: %u, Length: %u\n", (unsigned int)type, (unsigned int)length);
    fflush(stdout);

    if (serverSocket == INVALID_SOCKET) {
        printf("[DEBUG] Send failed: invalid socket.\n");
        fflush(stdout);
        return 0;
    }

    if (length > MAX_PACKET_SIZE - 1) {
        printf("[DEBUG] Send failed: packet too large.\n");
        fflush(stdout);
        return 0;
    }

    if (!lockInitialized) {
        printf("[DEBUG] Send failed: sendLock not initialized.\n");
        fflush(stdout);
        return 0;
    }

    frameLength = length + 1;
    networkLength = htonl(frameLength);

    memcpy(header, &networkLength, sizeof(header));

    printf("[DEBUG] Waiting for sendLock...\n");
    fflush(stdout);

    EnterCriticalSection(&sendLock);

    printf("[DEBUG] sendLock acquired.\n");
    fflush(stdout);

    printf("[DEBUG] Sending packet header...\n");
    fflush(stdout);

    result = sendAll(serverSocket, header, sizeof(header));

    printf("[DEBUG] Header send result: %d\n", result);
    fflush(stdout);

    if (result) {
        result = sendAll(serverSocket, (const char*)&type, 1);
        printf("[DEBUG] Type send result: %d\n", result);
        fflush(stdout);
    }

    if (result && length > 0) {
        printf("[DEBUG] Sending payload...\n");
        fflush(stdout);

        result = sendAll(serverSocket, (const char*)data, (int)length);

        printf("[DEBUG] Payload send result: %d\n", result);
        fflush(stdout);
    }

    LeaveCriticalSection(&sendLock);

    printf("[DEBUG] sendLock released.\n");
    printf("[DEBUG] ConnectSend finished. Result: %d\n", result);
    fflush(stdout);

    return result;
}

int ConnectReceive(uint8_t* type, uint8_t* data, uint32_t* length)
{
    uint32_t networkLength;
    uint32_t frameLength;

    if (serverSocket == INVALID_SOCKET || type == NULL || data == NULL || length == NULL) return 0;

    if (!receiveAll(serverSocket, (char*)&networkLength, sizeof(networkLength))) {
        printf("[DEBUG] Failed to receive packet header.\n");
        fflush(stdout);
        return 0;
    }

    frameLength = ntohl(networkLength);

    if (frameLength < 1 || frameLength > MAX_PACKET_SIZE) {
        printf("[DEBUG] Invalid packet length: %u\n", (unsigned int)frameLength);
        fflush(stdout);
        return 0;
    }

    if (!receiveAll(serverSocket, (char*)type, 1)) {
        printf("[DEBUG] Failed to receive packet type.\n");
        fflush(stdout);
        return 0;
    }

    *length = frameLength - 1;

    if (*length > 0 && !receiveAll(serverSocket, (char*)data, (int)*length)) {
        printf("[DEBUG] Failed to receive packet payload.\n");
        fflush(stdout);
        return 0;
    }

    printf("[DEBUG] Packet received. Type: %u, Length: %u\n", (unsigned int)*type, (unsigned int)*length);
    fflush(stdout);

    return 1;
}

const char* ConnectGetError(void) { return connectError; }