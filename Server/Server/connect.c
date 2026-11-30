#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <iphlpapi.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <conio.h>

#include "connect.h"
#include "room.h"

#pragma comment(lib, "Ws2_32.lib")
#pragma comment(lib, "Iphlpapi.lib")

#define MAX_CONNECTED_CLIENTS 1024

typedef struct {
    Client* client;
    int nameRegistered;
    char name[MAX_PLAYER_NAME + 1];
} ConnectedClient;

int SERVER_PORT = 0;

static ConnectedClient connectedClients[MAX_CONNECTED_CLIENTS];
static CRITICAL_SECTION clientsLock;
static int clientsLockReady = 0;

static int sendAll(
    SOCKET socket,
    const char* data,
    int length)
{
    int sent = 0;

    while (sent < length) {
        int result = send(
            socket,
            data + sent,
            length - sent,
            0
        );

        if (result == SOCKET_ERROR || result == 0) {
            return 0;
        }

        sent += result;
    }

    return 1;
}

static int receiveAll(
    SOCKET socket,
    char* data,
    int length)
{
    int received = 0;

    while (received < length) {
        int result = recv(
            socket,
            data + received,
            length - received,
            0
        );

        if (result == SOCKET_ERROR || result == 0) {
            return 0;
        }

        received += result;
    }

    return 1;
}

int SendPacket(
    Client* client,
    uint8_t type,
    const uint8_t* data,
    uint32_t length)
{
    uint32_t frameLength;
    uint32_t networkLength;

    char header[4];

    int result;

    if (client == NULL ||
        !client->connected ||
        length > MAX_PACKET_SIZE - 1) {
        return 0;
    }

    frameLength = length + 1;

    networkLength = htonl(frameLength);

    memcpy(
        header,
        &networkLength,
        sizeof(header)
    );

    EnterCriticalSection(&client->sendLock);

    result = sendAll(
        client->socket,
        header,
        sizeof(header)
    );

    if (result) {
        result = sendAll(
            client->socket,
            (const char*)&type,
            1
        );
    }

    if (result && length > 0) {
        result = sendAll(
            client->socket,
            (const char*)data,
            (int)length
        );
    }

    LeaveCriticalSection(&client->sendLock);

    return result;
}

int ReceivePacket(
    SOCKET socket,
    uint8_t* type,
    uint8_t* data,
    uint32_t* length)
{
    uint32_t networkLength;
    uint32_t frameLength;

    if (type == NULL ||
        data == NULL ||
        length == NULL) {
        return 0;
    }

    if (!receiveAll(
        socket,
        (char*)&networkLength,
        sizeof(networkLength))) {
        return 0;
    }

    frameLength = ntohl(networkLength);

    if (frameLength < 1 ||
        frameLength > MAX_PACKET_SIZE) {
        return 0;
    }

    if (!receiveAll(
        socket,
        (char*)type,
        1)) {
        return 0;
    }

    *length = frameLength - 1;

    if (*length > 0) {
        if (!receiveAll(
            socket,
            (char*)data,
            (int)*length)) {
            return 0;
        }
    }

    return 1;
}

static IN_ADDR GetDefaultMyIP(void)
{
    IN_ADDR address;

    ULONG bufferSize = 15000;

    ULONG flags =
        GAA_FLAG_SKIP_ANYCAST |
        GAA_FLAG_SKIP_MULTICAST |
        GAA_FLAG_SKIP_DNS_SERVER;

    ULONG result;

    DWORD interfaceIndex = 0;

    SOCKADDR_IN destination;

    PIP_ADAPTER_ADDRESSES adapters = NULL;
    PIP_ADAPTER_ADDRESSES adapter;

    memset(&address, 0, sizeof(address));
    memset(&destination, 0, sizeof(destination));

    destination.sin_family = AF_INET;

    InetPtonA(
        AF_INET,
        "1.1.1.1",
        &destination.sin_addr
    );

    if (GetBestInterfaceEx(
        (SOCKADDR*)&destination,
        &interfaceIndex) != NO_ERROR) {

        interfaceIndex = 0;
    }

    result = GetAdaptersAddresses(
        AF_INET,
        flags,
        NULL,
        NULL,
        &bufferSize
    );

    if (result != ERROR_BUFFER_OVERFLOW) {
        return address;
    }

    adapters = (PIP_ADAPTER_ADDRESSES)malloc(bufferSize);

    if (adapters == NULL) {
        return address;
    }

    result = GetAdaptersAddresses(
        AF_INET,
        flags,
        NULL,
        adapters,
        &bufferSize
    );

    if (result != NO_ERROR) {
        free(adapters);
        return address;
    }

    if (interfaceIndex != 0) {
        for (adapter = adapters;
            adapter != NULL;
            adapter = adapter->Next) {

            PIP_ADAPTER_UNICAST_ADDRESS unicast;

            if (adapter->OperStatus != IfOperStatusUp ||
                adapter->IfIndex != interfaceIndex) {
                continue;
            }

            for (unicast = adapter->FirstUnicastAddress;
                unicast != NULL;
                unicast = unicast->Next) {

                struct sockaddr_in* ipv4;

                if (unicast->Address.lpSockaddr == NULL ||
                    unicast->Address.lpSockaddr->sa_family != AF_INET) {
                    continue;
                }

                ipv4 = (struct sockaddr_in*)
                    unicast->Address.lpSockaddr;

                if (ipv4->sin_addr.s_addr != INADDR_ANY) {
                    address = ipv4->sin_addr;

                    free(adapters);
                    return address;
                }
            }
        }
    }

    free(adapters);

    return address;
}

static int registerConnectedClient(Client* client)
{
    int i;

    if (!clientsLockReady || client == NULL) {
        return 0;
    }

    EnterCriticalSection(&clientsLock);

    for (i = 0; i < MAX_CONNECTED_CLIENTS; i++) {
        if (connectedClients[i].client == NULL) {
            connectedClients[i].client = client;
            connectedClients[i].nameRegistered = 0;
            connectedClients[i].name[0] = '\0';

            LeaveCriticalSection(&clientsLock);

            return 1;
        }
    }

    LeaveCriticalSection(&clientsLock);

    return 0;
}

static void unregisterConnectedClient(Client* client)
{
    int i;

    if (!clientsLockReady || client == NULL) {
        return;
    }

    EnterCriticalSection(&clientsLock);

    client->connected = 0;

    for (i = 0; i < MAX_CONNECTED_CLIENTS; i++) {
        if (connectedClients[i].client == client) {
            memset(
                &connectedClients[i],
                0,
                sizeof(connectedClients[i])
            );

            break;
        }
    }

    LeaveCriticalSection(&clientsLock);
}

static int getConnectedClientCount(void)
{
    int i;
    int count = 0;

    if (!clientsLockReady) {
        return 0;
    }

    EnterCriticalSection(&clientsLock);

    for (i = 0; i < MAX_CONNECTED_CLIENTS; i++) {
        if (connectedClients[i].client != NULL) {
            count++;
        }
    }

    LeaveCriticalSection(&clientsLock);

    return count;
}

static int setClientName(
    Client* client,
    const uint8_t* data,
    uint32_t length)
{
    char candidate[MAX_PLAYER_NAME + 1];
    int clientIndex = -1;
    int i;
    int hasNonSpace = 0;

    if (client == NULL ||
        data == NULL ||
        length == 0 ||
        length > MAX_PLAYER_NAME ||
        !clientsLockReady) {
        return -1;
    }

    for (i = 0; i < (int)length; i++) {
        if (data[i] == '\0' ||
            data[i] == '\r' ||
            data[i] == '\n' ||
            data[i] < 32 ||
            data[i] == 127) {
            return -1;
        }

        if (data[i] != ' ' && data[i] != '\t') {
            hasNonSpace = 1;
        }
    }

    if (!hasNonSpace) {
        return -1;
    }

    memcpy(candidate, data, length);
    candidate[length] = '\0';

    EnterCriticalSection(&clientsLock);

    for (i = 0; i < MAX_CONNECTED_CLIENTS; i++) {
        if (connectedClients[i].client == client) {
            clientIndex = i;
            break;
        }
    }

    if (clientIndex < 0) {
        LeaveCriticalSection(&clientsLock);
        return -1;
    }

    for (i = 0; i < MAX_CONNECTED_CLIENTS; i++) {
        if (i == clientIndex ||
            connectedClients[i].client == NULL ||
            !connectedClients[i].client->connected ||
            !connectedClients[i].nameRegistered) {
            continue;
        }

        if (_stricmp(
            connectedClients[i].name,
            candidate) == 0) {

            LeaveCriticalSection(&clientsLock);

            return 0;
        }
    }

    memcpy(
        connectedClients[clientIndex].name,
        candidate,
        length + 1
    );

    connectedClients[clientIndex].nameRegistered = 1;

    memcpy(
        client->name,
        candidate,
        length + 1
    );

    LeaveCriticalSection(&clientsLock);

    return 1;
}

static int hasRegisteredClientName(Client* client)
{
    int i;
    int registered = 0;

    if (client == NULL || !clientsLockReady) {
        return 0;
    }

    EnterCriticalSection(&clientsLock);

    for (i = 0; i < MAX_CONNECTED_CLIENTS; i++) {
        if (connectedClients[i].client == client &&
            connectedClients[i].nameRegistered) {

            registered = 1;
            break;
        }
    }

    LeaveCriticalSection(&clientsLock);

    return registered;
}

static DWORD WINAPI clientThread(LPVOID parameter)
{
    Client* client = (Client*)parameter;

    uint8_t type;
    uint8_t data[MAX_PACKET_SIZE];

    uint32_t length;

    int namePrinted = 0;

    while (ReceivePacket(
        client->socket,
        &type,
        data,
        &length)) {

        if (type == MSG_DISCONNECT) {
            break;
        }

        if (type == MSG_SET_NAME) {
            int result = setClientName(
                client,
                data,
                length
            );

            if (result == 1) {
                SendPacket(
                    client,
                    MSG_NAME_ACCEPTED,
                    NULL,
                    0
                );

                if (!namePrinted) {
                    printf(
                        "%s가 서버에 연결되었습니다.\n",
                        client->name
                    );

                    namePrinted = 1;
                }
            }
            else if (result == 0) {
                const char* message =
                    "이미 사용 중인 닉네임입니다. 다른 닉네임을 입력하세요.";

                SendPacket(
                    client,
                    MSG_NAME_REJECTED,
                    (const uint8_t*)message,
                    (uint32_t)strlen(message)
                );
            }
            else {
                const char* message =
                    "닉네임은 공백이 아닌 1~16바이트로 입력해야 합니다.";

                SendPacket(
                    client,
                    MSG_NAME_REJECTED,
                    (const uint8_t*)message,
                    (uint32_t)strlen(message)
                );
            }

            continue;
        }

        if (!hasRegisteredClientName(client)) {
            const char* message =
                "게임을 이용하려면 닉네임을 먼저 등록해야 합니다.";

            SendPacket(
                client,
                MSG_NAME_REJECTED,
                (const uint8_t*)message,
                (uint32_t)strlen(message)
            );

            continue;
        }

        RoomHandleMessage(
            client,
            type,
            data,
            length
        );

        if (!namePrinted &&
            client->roomIndex >= 0) {

            printf(
                "%s님이 서버에 연결되었습니다.\n",
                client->name
            );

            namePrinted = 1;
        }
    }

    RoomDisconnect(client);

    shutdown(client->socket, SD_BOTH);

    closesocket(client->socket);

    unregisterConnectedClient(client);

    printf(
        "%s님의 연결이 끊어졌습니다.\n",
        client->name
    );

    DeleteCriticalSection(&client->sendLock);

    free(client);

    return 0;
}

void serverRun(void)
{
    WSADATA data;

    SOCKET listenSocket;

    struct sockaddr_in address;

    IN_ADDR serverIP;

    char serverIPText[16];

    int exclusive = 1;
    int result;
    int addressLength;

    if (WSAStartup(MAKEWORD(2, 2), &data) != 0) {
        return;
    }

    InitializeCriticalSection(&clientsLock);
    clientsLockReady = 1;

    RoomInit();

    listenSocket = socket(
        AF_INET,
        SOCK_STREAM,
        IPPROTO_TCP
    );

    if (listenSocket == INVALID_SOCKET) {
        DeleteCriticalSection(&clientsLock);
        clientsLockReady = 0;
        WSACleanup();
        return;
    }

    result = setsockopt(
        listenSocket,
        SOL_SOCKET,
        SO_EXCLUSIVEADDRUSE,
        (const char*)&exclusive,
        sizeof(exclusive)
    );

    if (result == SOCKET_ERROR) {
        closesocket(listenSocket);
        DeleteCriticalSection(&clientsLock);
        clientsLockReady = 0;
        WSACleanup();
        return;
    }

    memset(&address, 0, sizeof(address));

    address.sin_family = AF_INET;
    address.sin_addr.s_addr = htonl(INADDR_ANY);
    address.sin_port = htons(1252);

    result = bind(
        listenSocket,
        (struct sockaddr*)&address,
        sizeof(address)
    );

    if (result == SOCKET_ERROR) {
        closesocket(listenSocket);
        DeleteCriticalSection(&clientsLock);
        clientsLockReady = 0;
        WSACleanup();
        return;
    }

    addressLength = sizeof(address);

    result = getsockname(
        listenSocket,
        (struct sockaddr*)&address,
        &addressLength
    );

    if (result == SOCKET_ERROR) {
        closesocket(listenSocket);
        DeleteCriticalSection(&clientsLock);
        clientsLockReady = 0;
        WSACleanup();
        return;
    }

    SERVER_PORT = (int)ntohs(address.sin_port);

    result = listen(
        listenSocket,
        SOMAXCONN
    );

    if (result == SOCKET_ERROR) {
        SERVER_PORT = 0;
        closesocket(listenSocket);
        DeleteCriticalSection(&clientsLock);
        clientsLockReady = 0;
        WSACleanup();
        return;
    }

    serverIP = GetDefaultMyIP();

    if (serverIP.s_addr == INADDR_ANY ||
        InetNtopA(
            AF_INET,
            &serverIP,
            serverIPText,
            sizeof(serverIPText)
        ) == NULL) {

        memcpy(
            serverIPText,
            "127.0.0.1",
            sizeof("127.0.0.1")
        );
    }

    printf(
        "%s:%05d에서 서버 실행중\n",
        serverIPText,
        SERVER_PORT
    );
    printf("서버 종료: ESC\n");

    while (1) {
        SOCKET clientSocket;

        struct sockaddr_in clientAddress;

        int clientAddressLength = sizeof(clientAddress);

        Client* client;

        HANDLE thread;
        DWORD threadId;

        fd_set readSet;
        struct timeval timeout;

        FD_ZERO(&readSet);
        FD_SET(listenSocket, &readSet);

        timeout.tv_sec = 0;
        timeout.tv_usec = 100000;

        result = select(
            0,
            &readSet,
            NULL,
            NULL,
            &timeout
        );

        if (_kbhit()) {
            int key = _getch();

            if (key == 0 || key == 224) {
                _getch();
            }
            else if (key == 27) {
                int connectedCount = getConnectedClientCount();

                if (connectedCount == 0) {
                    printf("접속 중인 클라이언트가 없어 서버를 종료합니다.\n");
                    break;
                }

                printf(
                    "접속 중인 클라이언트가 %d명 있습니다.\n",
                    connectedCount
                );
                fflush(stdout);
            }
        }

        if (result == SOCKET_ERROR) {
            continue;
        }

        if (result == 0 || !FD_ISSET(listenSocket, &readSet)) {
            continue;
        }

        clientSocket = accept(
            listenSocket,
            (struct sockaddr*)&clientAddress,
            &clientAddressLength
        );

        if (clientSocket == INVALID_SOCKET) {
            continue;
        }

        client = (Client*)calloc(
            1,
            sizeof(Client)
        );

        if (client == NULL) {
            closesocket(clientSocket);
            continue;
        }

        client->socket = clientSocket;
        client->connected = 1;
        client->roomIndex = -1;
        client->slot = -1;

        memcpy(
            client->name,
            "PLAYER",
            sizeof("PLAYER")
        );

        if (InetNtopA(
            AF_INET,
            &clientAddress.sin_addr,
            client->ip,
            sizeof(client->ip)) == NULL) {

            memcpy(
                client->ip,
                "UNKNOWN",
                sizeof("UNKNOWN")
            );
        }

        InitializeCriticalSection(
            &client->sendLock
        );

        if (!registerConnectedClient(client)) {
            DeleteCriticalSection(&client->sendLock);
            closesocket(clientSocket);
            free(client);
            continue;
        }

        thread = CreateThread(
            NULL,
            0,
            clientThread,
            client,
            0,
            &threadId
        );

        if (thread == NULL) {
            unregisterConnectedClient(client);

            DeleteCriticalSection(
                &client->sendLock
            );

            closesocket(clientSocket);
            free(client);

            continue;
        }

        CloseHandle(thread);
    }

    closesocket(listenSocket);
    SERVER_PORT = 0;

    if (clientsLockReady) {
        DeleteCriticalSection(&clientsLock);
        clientsLockReady = 0;
    }

    WSACleanup();
}