
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0600
#endif

#ifndef ENABLE_VIRTUAL_TERMINAL_PROCESSING
#define ENABLE_VIRTUAL_TERMINAL_PROCESSING 0x0004
#endif

#define _CRT_SECURE_NO_WARNINGS

#include <stdio.h>
#include <stdlib.h>
#include <errno.h>
#include <string.h>
#include <windows.h>
#include <wchar.h>
#include <stdint.h>
#include <stdbool.h>

#include "system.h"
#include "gui.h"

#define SAVE_VERSION 1
#define SETTINGS_VERSION 1
#define RECORDS_VERSION 1

#define SETTINGS_FILE "settings.csv"
#define RECORDS_FILE "records.csv"

#define SCREEN_SIZE_SMALL 0
#define SCREEN_SIZE_NORMAL 1
#define SCREEN_SIZE_LARGE 2
#define SCREEN_SIZE_FULLSCREEN 3

#define COLOR_THEME_RAINBOW 0
#define COLOR_THEME_GRAYSCALE 1
#define COLOR_THEME_OCEAN 2
#define COLOR_THEME_DEFAULT 3

#define SAVE_HEADER \
    "version,mode,score," \
    "b00,b01,b02,b03," \
    "b10,b11,b12,b13," \
    "b20,b21,b22,b23," \
    "b30,b31,b32,b33"

typedef struct {
    uint8_t screenSize;
    uint8_t colorTheme;
} GameSettings;

typedef struct {
    uint64_t score2048;
    uint64_t score4096;
    uint64_t infiniteScore;
    uint8_t infiniteMaxTile;
} HighRecords;

static GameSettings settings = {
    SCREEN_SIZE_NORMAL,
    COLOR_THEME_DEFAULT
};

static HighRecords records = { 0 };

static void saveSettings(void)
{
    FILE* file = NULL;

    if (fopen_s(&file, SETTINGS_FILE, "w") != 0 || file == NULL) return;

    fprintf(file, "version,screenSize,colorTheme\n");
    fprintf(file, "%u,%u,%u\n", SETTINGS_VERSION, settings.screenSize, settings.colorTheme);

    fclose(file);
}

static void loadSettings(void)
{
    FILE* file = NULL;
    char header[128], line[128];
    unsigned int version, screenSize, colorTheme;

    if (fopen_s(&file, SETTINGS_FILE, "r") != 0 || file == NULL) return;

    if (fgets(header, sizeof(header), file) == NULL ||
        fgets(line, sizeof(line), file) == NULL) {
        fclose(file);
        return;
    }

    header[strcspn(header, "\r\n")] = '\0';

    if (strcmp(header, "version,screenSize,colorTheme") != 0 ||
        sscanf_s(line, "%u,%u,%u", &version, &screenSize, &colorTheme) != 3 ||
        version != SETTINGS_VERSION ||
        screenSize > SCREEN_SIZE_FULLSCREEN ||
        colorTheme > COLOR_THEME_DEFAULT) {
        fclose(file);
        return;
    }

    fclose(file);

    settings.screenSize = (uint8_t)screenSize;
    settings.colorTheme = (uint8_t)colorTheme;
}

static void saveRecords(void)
{
    FILE* file = NULL;

    if (fopen_s(&file, RECORDS_FILE, "w") != 0 || file == NULL) return;

    if (fprintf(file, "version,score2048,score4096,infiniteScore,infiniteMaxTile\n") < 0 ||
        fprintf(file, "%u,%llu,%llu,%llu,%u\n",
            RECORDS_VERSION,
            (unsigned long long)records.score2048,
            (unsigned long long)records.score4096,
            (unsigned long long)records.infiniteScore,
            records.infiniteMaxTile) < 0) {
        fclose(file);
        return;
    }

    fclose(file);
}

static void loadRecords(void)
{
    FILE* file = NULL;
    char header[256], line[256];
    unsigned int version, maxTile;
    unsigned long long score2048, score4096, infiniteScore;

    if (fopen_s(&file, RECORDS_FILE, "r") != 0 || file == NULL) return;

    if (fgets(header, sizeof(header), file) == NULL ||
        fgets(line, sizeof(line), file) == NULL) {
        fclose(file);
        return;
    }

    header[strcspn(header, "\r\n")] = '\0';

    if (strcmp(header, "version,score2048,score4096,infiniteScore,infiniteMaxTile") != 0 ||
        sscanf_s(line, "%u,%llu,%llu,%llu,%u",
            &version, &score2048, &score4096, &infiniteScore, &maxTile) != 5 ||
        version != RECORDS_VERSION ||
        maxTile > 63) {
        fclose(file);
        return;
    }

    fclose(file);

    records.score2048 = (uint64_t)score2048;
    records.score4096 = (uint64_t)score4096;
    records.infiniteScore = (uint64_t)infiniteScore;
    records.infiniteMaxTile = (uint8_t)maxTile;
}

static void resizeConsole(void)
{
    int targetWidth, targetHeight, fontWidth, fontHeight;

    switch (settings.screenSize) {
    case SCREEN_SIZE_SMALL:
        targetWidth = 80;
        targetHeight = 25;
        fontWidth = 12;
        fontHeight = 24;
        break;

    case SCREEN_SIZE_LARGE:
    case SCREEN_SIZE_FULLSCREEN:
        targetWidth = 120;
        targetHeight = 40;
        fontWidth = 18;
        fontHeight = 34;
        break;

    case SCREEN_SIZE_NORMAL:
    default:
        targetWidth = 100;
        targetHeight = 32;
        fontWidth = 15;
        fontHeight = 29;
        break;
    }

    guiSetFullscreen(0);
    guiSetScreenSize(targetWidth, targetHeight, fontWidth, fontHeight);

    if (settings.screenSize == SCREEN_SIZE_FULLSCREEN) guiSetFullscreen(1);
}

void loadSystemData(void)
{
    settings.screenSize = SCREEN_SIZE_NORMAL;
    settings.colorTheme = COLOR_THEME_DEFAULT;
    memset(&records, 0, sizeof(records));

    loadSettings();
    loadRecords();
    resizeConsole();
}

int getCellWidth(void)
{
    switch (settings.screenSize) {
    case SCREEN_SIZE_SMALL:
        return 5;
    case SCREEN_SIZE_LARGE:
    case SCREEN_SIZE_FULLSCREEN:
        return 9;
    default:
        return 7;
    }
}

int getCellHeight(void)
{
    switch (settings.screenSize) {
    case SCREEN_SIZE_SMALL:
        return 1;
    case SCREEN_SIZE_LARGE:
    case SCREEN_SIZE_FULLSCREEN:
        return 5;
    default:
        return 3;
    }
}

void getTileColors(uint8_t value, uint8_t* foreground, uint8_t* background)
{
    static const uint8_t defaultBackground[] = {
        8, 1, 2, 3, 4, 5, 6, 7, 9, 10, 11, 12, 13, 14, 255, 255
    };
    static const uint8_t defaultForeground[] = {
        255, 255, 255, 0, 255, 255, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0
    };
    static const uint8_t rainbowBackground[] = { 196, 208, 226, 46, 21, 93, 129 };
    static const uint8_t rainbowForeground[] = { 255, 0, 0, 0, 255, 255, 255 };
    static const uint8_t grayscaleBackground[] = { 232, 236, 240, 248, 255 };
    static const uint8_t grayscaleForeground[] = { 255, 255, 255, 0, 0 };
    static const uint8_t oceanBackground[] = { 153, 117, 39, 25, 17 };
    static const uint8_t oceanForeground[] = { 17, 17, 255, 255, 255 };

    const uint8_t* backgrounds;
    const uint8_t* foregrounds;
    size_t count, index;

    if (foreground == NULL || background == NULL) return;

    switch (settings.colorTheme) {
    case COLOR_THEME_DEFAULT:
        backgrounds = defaultBackground;
        foregrounds = defaultForeground;
        count = sizeof(defaultBackground) / sizeof(defaultBackground[0]);
        index = (size_t)value % count;
        break;

    case COLOR_THEME_GRAYSCALE:
        backgrounds = grayscaleBackground;
        foregrounds = grayscaleForeground;
        count = sizeof(grayscaleBackground) / sizeof(grayscaleBackground[0]);
        if (value == 0) {
            *foreground = 255;
            *background = 236;
            return;
        }
        index = (size_t)value - 1;
        break;

    case COLOR_THEME_OCEAN:
        backgrounds = oceanBackground;
        foregrounds = oceanForeground;
        count = sizeof(oceanBackground) / sizeof(oceanBackground[0]);
        if (value == 0) {
            *foreground = 255;
            *background = 236;
            return;
        }
        index = (size_t)value - 1;
        break;

    case COLOR_THEME_RAINBOW:
    default:
        backgrounds = rainbowBackground;
        foregrounds = rainbowForeground;
        count = sizeof(rainbowBackground) / sizeof(rainbowBackground[0]);
        if (value == 0) {
            *foreground = 255;
            *background = 236;
            return;
        }
        index = (size_t)value - 1;
        break;
    }

    if (index >= count) index = count - 1;

    *foreground = foregrounds[index];
    *background = backgrounds[index];
}

static void changeSettings(int selected, int direction)
{
    int value;

    if (selected == 0) {
        value = (int)settings.screenSize + direction;
        if (value < SCREEN_SIZE_SMALL) value = SCREEN_SIZE_FULLSCREEN;
        if (value > SCREEN_SIZE_FULLSCREEN) value = SCREEN_SIZE_SMALL;

        settings.screenSize = (uint8_t)value;
        saveSettings();
        resizeConsole();
    }
    else if (selected == 1) {
        value = (int)settings.colorTheme + direction;
        if (value < COLOR_THEME_RAINBOW) value = COLOR_THEME_DEFAULT;
        if (value > COLOR_THEME_DEFAULT) value = COLOR_THEME_RAINBOW;

        settings.colorTheme = (uint8_t)value;
        saveSettings();
    }
}

static bool confirmReset(void)
{
    guiSystem("cls");

    printWideText(L"게임 데이터 초기화\n\n");
    printWideText(L"모든 게임 저장 파일과 최고 기록이 삭제됩니다.\n");
    printWideText(L"화면 크기와 색상 테마 설정은 유지됩니다.\n\n");
    printWideText(L"초기화하시겠습니까? (Y/N)");

    while (1) {
        switch (readKey()) {
        case 'y':
        case 'Y':
            return true;
        case 'n':
        case 'N':
        case 27:
            return false;
        }
    }
}

static bool resetGameData(void)
{
    const char* saveFiles[] = {
        "save_2048.csv",
        "save_4096.csv",
        "save_infinite.csv",
        RECORDS_FILE
    };

    bool success = true;

    for (int i = 0; i < 4; i++) {
        errno = 0;
        if (remove(saveFiles[i]) != 0 && errno != ENOENT) success = false;
    }

    memset(&records, 0, sizeof(records));
    return success;
}

static void drawSettingsMenu(int selected)
{
    const wchar_t* screenNames[] = { L"작게", L"보통", L"크게", L"전체화면" };
    const wchar_t* themeNames[] = { L"무지개", L"흑백", L"바다색", L"기본" };

    int width, height;
    int x, y, titleX;

    guiSystem("cls");
    getConsoleSize(&width, &height);

    x = (width - 28) / 2;
    y = (height - 11) / 2;
    titleX = (width - 12) / 2;

    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (titleX < 0) titleX = 0;

    MoveCursor(titleX, y);
    printWideText(L"게임 환경 설정");

    MoveCursor(x + 2, y + 2);
    printWideText(L"화면 크기 : ");
    printWideText(screenNames[settings.screenSize]);

    MoveCursor(x + 2, y + 4);
    printWideText(L"색상 테마 : ");
    printWideText(themeNames[settings.colorTheme]);

    MoveCursor(x + 2, y + 6);
    printWideText(L"게임 데이터 초기화");

    MoveCursor(x + 2, y + 8);
    printWideText(L"돌아가기");

    MoveCursor(x, y + 2 + selected * 2);
    guiPrintf(">");

    MoveCursor(x, y + 11);
    printWideText(L"방향키: 이동 및 변경  Enter: 선택  ESC: 돌아가기");

    fflush(stdout);
}

void showSettingsMenu(void)
{
    int selected = 0;
    int key;

    while (1) {
        drawSettingsMenu(selected);
        key = readKey();

        if (key == 27) {
            saveSettings();
            return;
        }

        switch (key) {
        case 65:
            if (selected > 0) selected--;
            break;
        case 66:
            if (selected < 3) selected++;
            break;
        case 67:
            if (selected < 2) changeSettings(selected, 1);
            break;
        case 68:
            if (selected < 2) changeSettings(selected, -1);
            break;
        case '\r':
            if (selected == 3) {
                saveSettings();
                return;
            }

            if (selected == 2) {
                if (confirmReset()) {
                    bool success = resetGameData();

                    guiSystem("cls");
                    printWideText(success
                        ? L"게임 데이터가 초기화되었습니다.\n\n"
                        : L"일부 파일을 초기화하지 못했습니다.\n\n");
                    printWideText(L"아무 키나 누르면 돌아갑니다.");
                    readKey();
                }
                break;
            }

            changeSettings(selected, 1);
            break;
        }
    }
}

static uint64_t getTileValue(uint8_t exponent)
{
    if (exponent == 0) return 0;
    if (exponent >= 64) return UINT64_MAX;
    return (uint64_t)1 << exponent;
}

void updateHighRecords(int mode, uint64_t score, const uint8_t board[SIZE][SIZE])
{
    uint8_t maxTile = 0;
    bool changed = false;

    if (board == NULL) return;

    for (int x = 0; x < SIZE; x++) {
        for (int y = 0; y < SIZE; y++) {
            if (board[x][y] > maxTile) maxTile = board[x][y];
        }
    }

    switch (mode) {
    case 0:
        if (score > records.score2048) {
            records.score2048 = score;
            changed = true;
        }
        break;

    case 1:
        if (score > records.score4096) {
            records.score4096 = score;
            changed = true;
        }
        break;

    case 2:
        if (score > records.infiniteScore) {
            records.infiniteScore = score;
            changed = true;
        }
        if (maxTile > records.infiniteMaxTile) {
            records.infiniteMaxTile = maxTile;
            changed = true;
        }
        break;
    }

    if (changed) saveRecords();
}

void showHighRecords(void)
{
    wchar_t line[160];

    guiSystem("cls");
    printWideText(L"최고 기록\n\n");

    swprintf_s(line, 160, L"2048 최고 점수 : %llu\n", (unsigned long long)records.score2048);
    printWideText(line);

    swprintf_s(line, 160, L"4096 최고 점수 : %llu\n", (unsigned long long)records.score4096);
    printWideText(line);

    swprintf_s(line, 160, L"무한 모드 최고 점수 : %llu\n", (unsigned long long)records.infiniteScore);
    printWideText(line);

    swprintf_s(line, 160, L"무한 모드 최고 타일 : %llu\n\n",
        (unsigned long long)getTileValue(records.infiniteMaxTile));
    printWideText(line);

    printWideText(L"아무 키나 누르면 돌아갑니다.");
    readKey();
}

void MoveCursor(int x, int y)
{
    guiMoveCursor(x, y);
}

void printWideText(const wchar_t* text)
{
    if (text != NULL) guiWriteWide(text);
}

static int getKeyCode(void)
{
    int key = guiGetch();
    return key == 0 ? 256 + guiGetch() : key;
}

int readKey(void)
{
    int key = getKeyCode();

    switch (key) {
    case 256 + 75: return 68;
    case 256 + 77: return 67;
    case 256 + 72: return 65;
    case 256 + 80: return 66;
    default: return key;
    }
}

int ControlKey(void)
{
    switch (readKey()) {
    case 65:
        return UP;
    case 66:
        return DOWN;
    case '\r':
        return ENTER;
    default:
        return 0;
    }
}

static const char* getSaveFileName(int mode)
{
    switch (mode) {
    case 0:
        return "save_2048.csv";
    case 1:
        return "save_4096.csv";
    case 2:
        return "save_infinite.csv";
    default:
        return NULL;
    }
}

static const wchar_t* getModeName(int mode)
{
    switch (mode) {
    case 0:
        return L"2048";
    case 1:
        return L"4096";
    case 2:
        return L"무한";
    default:
        return L"알 수 없음";
    }
}

void getConsoleSize(int* width, int* height)
{
    if (width != NULL) *width = guiGetColumns();
    if (height != NULL) *height = guiGetRows();
}

static void showPauseSettings(void)
{
    showSettingsMenu();
}

static bool confirmSave(int mode)
{
    guiSystem("cls");

    printWideText(L"저장 확인\n\n");
    printWideText(getModeName(mode));
    printWideText(L" 모드의 저장 파일을 덮어쓸 수 있습니다.\n\n");
    printWideText(L"저장하시겠습니까? (Y/N)");

    while (1) {
        switch (readKey()) {
        case 'y':
        case 'Y':
            return true;
        case 'n':
        case 'N':
        case 27:
            return false;
        }
    }
}

int pauseMenu(int mode)
{
    const wchar_t* menuItems[] = {
        L"계속하기",
        L"저장하기",
        L"설정",
        L"다시 시작",
        L"싱글 플레이 메뉴로 돌아가기"
    };

    int width, height;
    int x, y, titleX;
    int selected = 0;

    while (1) {
        guiSystem("cls");
        getConsoleSize(&width, &height);

        x = (width - 25) / 2 + 2;
        titleX = (width - 10) / 2;
        y = (height - 11) / 2;

        if (x < 2) x = 2;
        if (titleX < 0) titleX = 0;
        if (y < 0) y = 0;

        MoveCursor(titleX, y);
        printWideText(L"일시정지");

        for (int i = 0; i < 5; i++) {
            MoveCursor(x, y + 2 + i * 2);
            printWideText(menuItems[i]);
        }

        MoveCursor(x - 2, y + 2 + selected * 2);
        guiPrintf(">");
        fflush(stdout);

        while (1) {
            int key = readKey();

            if (key == 27) return PAUSE_CONTINUE;

            if (key == 65 && selected > 0) {
                MoveCursor(x - 2, y + 2 + selected * 2);
                guiPrintf(" ");
                selected--;
                MoveCursor(x - 2, y + 2 + selected * 2);
                guiPrintf(">");
            }
            else if (key == 66 && selected < 4) {
                MoveCursor(x - 2, y + 2 + selected * 2);
                guiPrintf(" ");
                selected++;
                MoveCursor(x - 2, y + 2 + selected * 2);
                guiPrintf(">");
            }
            else if (key == '\r') {
                break;
            }

            fflush(stdout);
        }

        switch (selected) {
        case 0:
            return PAUSE_CONTINUE;
        case 1:
            if (confirmSave(mode)) return PAUSE_SAVE;
            break;
        case 2:
            showPauseSettings();
            break;
        case 3:
            return PAUSE_RESTART;
        case 4:
            return PAUSE_RETURN_TO_SINGLE_MENU;
        }
    }
}

bool saveGame(int mode, uint64_t score, uint8_t board[SIZE][SIZE])
{
    FILE* file = NULL;
    const char* fileName = getSaveFileName(mode);
    bool success = true;

    if (fileName == NULL || board == NULL) return false;

    for (int x = 0; x < SIZE; x++) {
        for (int y = 0; y < SIZE; y++) {
            if (board[x][y] > 63) return false;
        }
    }

    if (fopen_s(&file, fileName, "w") != 0 || file == NULL) return false;

    if (fprintf(file, SAVE_HEADER "\n") < 0 ||
        fprintf(file, "%d,%d,%llu", SAVE_VERSION, mode, (unsigned long long)score) < 0) {
        success = false;
    }

    for (int x = 0; x < SIZE && success; x++) {
        for (int y = 0; y < SIZE; y++) {
            if (fprintf(file, ",%u", board[x][y]) < 0) {
                success = false;
                break;
            }
        }
    }

    if (success && fprintf(file, "\n") < 0) success = false;
    if (fclose(file) != 0) success = false;

    return success;
}

bool loadGame(int mode, uint64_t* score, uint8_t board[SIZE][SIZE])
{
    FILE* file = NULL;
    const char* fileName = getSaveFileName(mode);
    char header[256], line[512];

    unsigned int version, loadedMode;
    unsigned int tiles[SIZE][SIZE];
    unsigned long long loadedScore;
    int fields;

    if (fileName == NULL || score == NULL || board == NULL) return false;
    if (fopen_s(&file, fileName, "r") != 0 || file == NULL) return false;

    if (fgets(header, sizeof(header), file) == NULL) {
        fclose(file);
        return false;
    }

    header[strcspn(header, "\r\n")] = '\0';

    if (strcmp(header, SAVE_HEADER) != 0 || fgets(line, sizeof(line), file) == NULL) {
        fclose(file);
        return false;
    }

    fields = sscanf_s(
        line,
        "%u,%u,%llu,"
        "%u,%u,%u,%u,"
        "%u,%u,%u,%u,"
        "%u,%u,%u,%u,"
        "%u,%u,%u,%u",
        &version, &loadedMode, &loadedScore,
        &tiles[0][0], &tiles[0][1], &tiles[0][2], &tiles[0][3],
        &tiles[1][0], &tiles[1][1], &tiles[1][2], &tiles[1][3],
        &tiles[2][0], &tiles[2][1], &tiles[2][2], &tiles[2][3],
        &tiles[3][0], &tiles[3][1], &tiles[3][2], &tiles[3][3]
    );

    fclose(file);

    if (fields != 19 || version != SAVE_VERSION || loadedMode != (unsigned int)mode) return false;

    for (int x = 0; x < SIZE; x++) {
        for (int y = 0; y < SIZE; y++) {
            if (tiles[x][y] > 63) return false;
        }
    }

    *score = (uint64_t)loadedScore;

    for (int x = 0; x < SIZE; x++) {
        for (int y = 0; y < SIZE; y++) {
            board[x][y] = (uint8_t)tiles[x][y];
        }
    }

    return true;
}

void waitAfterMove(void)
{
    Sleep(150);
}

void signal_callback_handler(int signum)
{
    guiPrintf("         TERMINATED         \n");
    exit(signum);
}
