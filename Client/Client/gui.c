#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>
#include <stdint.h>
#include <limits.h>

#include "gui.h"

#define GUI_MAX_COLS 160
#define GUI_MAX_ROWS 60
#define GUI_QUEUE_SIZE 4096

typedef struct {
    wchar_t ch;
    unsigned char fg;
    unsigned char bg;
} GuiCell;

typedef struct {
    HWND edit;
    int done;
    int accepted;
    wchar_t* output;
    size_t capacity;
} PromptState;

static GuiCell cells[GUI_MAX_ROWS][GUI_MAX_COLS];

static HWND mainWindow;
static HFONT gameFont;
static HBRUSH paletteBrushes[256];

static int columns = 100;
static int rows = 32;
static int cellWidth = 10;
static int cellHeight = 20;

static int cursorX;
static int cursorY;
static int cursorVisible = 1;

static unsigned char currentFg = 7;
static unsigned char currentBg = 0;

static int initialized;
static int fullscreen;

static DWORD savedStyle;
static DWORD savedExStyle;

static WINDOWPLACEMENT savedPlacement = { sizeof(WINDOWPLACEMENT) };

static int keyQueue[GUI_QUEUE_SIZE];
static volatile LONG queueRead;
static volatile LONG queueWrite;

static int escState;
static int csiParams[8];
static int csiCount;
static int csiValue;
static int csiHasValue;
static int csiPrivate;

static wchar_t pendingHighSurrogate;

static CRITICAL_SECTION screenLock;
static int screenLockInitialized;

static COLORREF paletteColor(int index)
{
    static const COLORREF basic[16] = {
        RGB(0, 0, 0), RGB(128, 0, 0), RGB(0, 128, 0), RGB(128, 128, 0),
        RGB(0, 0, 128), RGB(128, 0, 128), RGB(0, 128, 128), RGB(192, 192, 192),
        RGB(128, 128, 128), RGB(255, 0, 0), RGB(0, 255, 0), RGB(255, 255, 0),
        RGB(0, 0, 255), RGB(255, 0, 255), RGB(0, 255, 255), RGB(255, 255, 255)
    };

    int n;
    int r;
    int g;
    int b;

    if (index < 0) {
        index = 0;
    }

    if (index > 255) {
        index = 255;
    }

    if (index < 16) {
        return basic[index];
    }

    if (index >= 232) {
        n = 8 + (index - 232) * 10;
        return RGB(n, n, n);
    }

    n = index - 16;
    r = n / 36;
    g = (n / 6) % 6;
    b = n % 6;

    r = r ? 55 + r * 40 : 0;
    g = g ? 55 + g * 40 : 0;
    b = b ? 55 + b * 40 : 0;

    return RGB(r, g, b);
}

static int pushKey(int key)
{
    LONG w = InterlockedCompareExchange(&queueWrite, 0, 0);
    LONG r = InterlockedCompareExchange(&queueRead, 0, 0);
    LONG next = (w + 1) % GUI_QUEUE_SIZE;

    if (next == r) {
        return 0;
    }

    if (key == 0 && (w + 2) % GUI_QUEUE_SIZE == r) {
        return 0;
    }

    keyQueue[w] = key;
    InterlockedExchange(&queueWrite, next);

    return 1;
}

static int popKey(void)
{
    LONG r = InterlockedCompareExchange(&queueRead, 0, 0);
    LONG w = InterlockedCompareExchange(&queueWrite, 0, 0);

    int value;

    if (r == w) {
        return -1;
    }

    value = keyQueue[r];
    InterlockedExchange(&queueRead, (r + 1) % GUI_QUEUE_SIZE);

    return value;
}

static int isWide(wchar_t ch)
{
    return (ch >= 0x1100 && ch <= 0x11FF) ||
        (ch >= 0x2E80 && ch <= 0xA4CF) ||
        (ch >= 0xAC00 && ch <= 0xD7A3) ||
        (ch >= 0xD7B0 && ch <= 0xD7FF) ||
        (ch >= 0xF900 && ch <= 0xFAFF) ||
        (ch >= 0xFE10 && ch <= 0xFE6F) ||
        (ch >= 0xFF01 && ch <= 0xFF60) ||
        (ch >= 0xFFE0 && ch <= 0xFFE6);
}

static void clearCells(void)
{
    int x;
    int y;

    for (y = 0; y < GUI_MAX_ROWS; ++y) {
        for (x = 0; x < GUI_MAX_COLS; ++x) {
            cells[y][x].ch = L' ';
            cells[y][x].fg = 7;
            cells[y][x].bg = 0;
        }
    }

    cursorX = 0;
    cursorY = 0;
}

static void scrollCellsUp(void)
{
    int x;

    if (rows > 1) {
        memmove(cells[0], cells[1], (size_t)(rows - 1) * sizeof(cells[0]));
    }

    for (x = 0; x < columns; ++x) {
        cells[rows - 1][x].ch = L' ';
        cells[rows - 1][x].fg = currentFg;
        cells[rows - 1][x].bg = currentBg;
    }
}

static void putChar(wchar_t ch)
{
    int width;
    int spaces;
    int i;

    if (ch == L'\r') {
        cursorX = 0;
        return;
    }

    if (ch == L'\n') {
        cursorX = 0;

        if (cursorY < rows - 1) {
            cursorY++;
        }
        else {
            scrollCellsUp();
        }

        return;
    }

    if (ch == L'\b') {
        if (cursorX > 0) {
            cursorX--;
        }

        return;
    }

    if (ch == L'\t') {
        spaces = 4 - cursorX % 4;

        for (i = 0; i < spaces; ++i) {
            putChar(L' ');
        }

        return;
    }

    if (ch < 32) {
        return;
    }

    width = isWide(ch) ? 2 : 1;

    if (cursorX >= columns || (width == 2 && cursorX == columns - 1)) {
        cursorX = 0;

        if (cursorY < rows - 1) {
            cursorY++;
        }
        else {
            scrollCellsUp();
        }
    }

    if (cursorY < 0 || cursorY >= GUI_MAX_ROWS || cursorX < 0 || cursorX >= GUI_MAX_COLS) {
        return;
    }

    cells[cursorY][cursorX].ch = ch;
    cells[cursorY][cursorX].fg = currentFg;
    cells[cursorY][cursorX].bg = currentBg;

    if (width == 2 && cursorX + 1 < GUI_MAX_COLS) {
        cells[cursorY][cursorX + 1].ch = 0;
        cells[cursorY][cursorX + 1].fg = currentFg;
        cells[cursorY][cursorX + 1].bg = currentBg;
    }

    cursorX += width;
}

static void executeCsi(wchar_t finalChar)
{
    int i;
    int x;
    int y;
    int p0 = csiCount > 0 ? csiParams[0] : 0;
    int amount = p0 > 0 ? p0 : 1;

    if (finalChar == L'H' || finalChar == L'f') {
        cursorY = (csiCount > 0 && csiParams[0] > 0 ? csiParams[0] : 1) - 1;
        cursorX = (csiCount > 1 && csiParams[1] > 0 ? csiParams[1] : 1) - 1;

        if (cursorY >= rows) {
            cursorY = rows - 1;
        }

        if (cursorX >= columns) {
            cursorX = columns - 1;
        }

        if (cursorY < 0) {
            cursorY = 0;
        }

        if (cursorX < 0) {
            cursorX = 0;
        }
    }
    else if (finalChar == L'A') {
        cursorY -= amount;

        if (cursorY < 0) {
            cursorY = 0;
        }
    }
    else if (finalChar == L'B') {
        cursorY += amount;

        if (cursorY >= rows) {
            cursorY = rows - 1;
        }
    }
    else if (finalChar == L'C') {
        cursorX += amount;

        if (cursorX >= columns) {
            cursorX = columns - 1;
        }
    }
    else if (finalChar == L'D') {
        cursorX -= amount;

        if (cursorX < 0) {
            cursorX = 0;
        }
    }
    else if (finalChar == L'J') {
        if (p0 == 2) {
            for (y = 0; y < rows; ++y) {
                for (x = 0; x < columns; ++x) {
                    cells[y][x].ch = L' ';
                    cells[y][x].fg = currentFg;
                    cells[y][x].bg = currentBg;
                }
            }
        }
        else if (p0 == 0) {
            for (y = cursorY; y < rows; ++y) {
                for (x = (y == cursorY ? cursorX : 0); x < columns; ++x) {
                    cells[y][x].ch = L' ';
                    cells[y][x].fg = currentFg;
                    cells[y][x].bg = currentBg;
                }
            }
        }
        else if (p0 == 1) {
            for (y = 0; y <= cursorY; ++y) {
                for (x = 0; x < (y == cursorY ? cursorX + 1 : columns); ++x) {
                    cells[y][x].ch = L' ';
                    cells[y][x].fg = currentFg;
                    cells[y][x].bg = currentBg;
                }
            }
        }
    }
    else if (finalChar == L'K') {
        if (p0 == 0) {
            for (x = cursorX; x < columns; ++x) {
                cells[cursorY][x].ch = L' ';
                cells[cursorY][x].fg = currentFg;
                cells[cursorY][x].bg = currentBg;
            }
        }
        else if (p0 == 1) {
            for (x = 0; x <= cursorX; ++x) {
                cells[cursorY][x].ch = L' ';
                cells[cursorY][x].fg = currentFg;
                cells[cursorY][x].bg = currentBg;
            }
        }
        else if (p0 == 2) {
            for (x = 0; x < columns; ++x) {
                cells[cursorY][x].ch = L' ';
                cells[cursorY][x].fg = currentFg;
                cells[cursorY][x].bg = currentBg;
            }
        }
    }
    else if (finalChar == L'm') {
        for (i = 0; i < csiCount; ++i) {
            int v = csiParams[i];

            if (v == 0) {
                currentFg = 7;
                currentBg = 0;
            }
            else if (v == 39) {
                currentFg = 7;
            }
            else if (v == 49) {
                currentBg = 0;
            }
            else if (v == 38 && i + 2 < csiCount && csiParams[i + 1] == 5) {
                int color = csiParams[i + 2];

                if (color > 255) {
                    color = 255;
                }

                currentFg = (unsigned char)color;
                i += 2;
            }
            else if (v == 48 && i + 2 < csiCount && csiParams[i + 1] == 5) {
                int color = csiParams[i + 2];

                if (color > 255) {
                    color = 255;
                }

                currentBg = (unsigned char)color;
                i += 2;
            }
            else if (v >= 30 && v <= 37) {
                currentFg = (unsigned char)(v - 30);
            }
            else if (v >= 90 && v <= 97) {
                currentFg = (unsigned char)(v - 90 + 8);
            }
            else if (v >= 40 && v <= 47) {
                currentBg = (unsigned char)(v - 40);
            }
            else if (v >= 100 && v <= 107) {
                currentBg = (unsigned char)(v - 100 + 8);
            }
        }
    }
    else if ((finalChar == L'l' || finalChar == L'h') && csiPrivate && p0 == 25) {
        cursorVisible = finalChar == L'h';
    }
}

void feedWide(const wchar_t* text)
{
    const wchar_t* p;

    if (!text) {
        return;
    }

    if (screenLockInitialized) {
        EnterCriticalSection(&screenLock);
    }

    for (p = text; *p; ++p) {
        wchar_t ch = *p;

        if (escState == 0) {
            if (ch == 27) {
                escState = 1;
                continue;
            }

            putChar(ch);
        }
        else if (escState == 1) {
            if (ch == L'[') {
                escState = 2;
                csiCount = 0;
                csiValue = 0;
                csiHasValue = 0;
                csiPrivate = 0;
                memset(csiParams, 0, sizeof(csiParams));
            }
            else {
                escState = ch == 27 ? 1 : 0;
            }
        }
        else {
            if (ch >= L'0' && ch <= L'9') {
                if (csiValue < 100000) {
                    csiValue = csiValue * 10 + (int)(ch - L'0');

                    if (csiValue > 100000) {
                        csiValue = 100000;
                    }
                }

                csiHasValue = 1;
            }
            else if (ch == L';') {
                if (csiCount < 8) {
                    csiParams[csiCount++] = csiHasValue ? csiValue : 0;
                }

                csiValue = 0;
                csiHasValue = 0;
            }
            else if (ch == L'?' && csiCount == 0 && !csiHasValue) {
                csiPrivate = 1;
            }
            else if (ch == 27) {
                escState = 1;
                csiCount = 0;
                csiValue = 0;
                csiHasValue = 0;
                csiPrivate = 0;
            }
            else {
                if (csiCount < 8) {
                    csiParams[csiCount++] = csiHasValue ? csiValue : 0;
                }

                executeCsi(ch);
                escState = 0;
            }
        }
    }

    if (screenLockInitialized) {
        LeaveCriticalSection(&screenLock);
    }

    if (mainWindow) {
        InvalidateRect(mainWindow, NULL, FALSE);
    }
}

static void drawWindow(HDC dc)
{
    int x;
    int y;
    int offsetX;
    int offsetY;
    int contentWidth;
    int contentHeight;
    int textY;
    int textHeight;

    RECT clientRect;
    RECT rc;
    TEXTMETRICW tm;

    HBRUSH brush;
    HGDIOBJ oldFont = NULL;

    if (!mainWindow) {
        return;
    }

    if (screenLockInitialized) {
        EnterCriticalSection(&screenLock);
    }

    GetClientRect(mainWindow, &clientRect);

    FillRect(dc, &clientRect, (HBRUSH)GetStockObject(BLACK_BRUSH));

    contentWidth = columns * cellWidth;
    contentHeight = rows * cellHeight;

    offsetX = (clientRect.right - contentWidth) / 2;
    offsetY = (clientRect.bottom - contentHeight) / 2;

    if (offsetX < 0) {
        offsetX = 0;
    }

    if (offsetY < 0) {
        offsetY = 0;
    }

    SetBkMode(dc, TRANSPARENT);

    if (gameFont) {
        oldFont = SelectObject(dc, gameFont);

        if (oldFont == HGDI_ERROR) {
            oldFont = NULL;
        }
    }

    if (GetTextMetricsW(dc, &tm)) {
        textHeight = tm.tmHeight;
    }
    else {
        textHeight = cellHeight;
    }

    textY = (cellHeight - textHeight) / 2;

    if (textY < 0) {
        textY = 0;
    }

    for (y = 0; y < rows; ++y) {
        for (x = 0; x < columns; ++x) {
            GuiCell* c = &cells[y][x];

            rc.left = offsetX + x * cellWidth;
            rc.top = offsetY + y * cellHeight;
            rc.right = rc.left + cellWidth;
            rc.bottom = rc.top + cellHeight;

            brush = paletteBrushes[c->bg];

            if (!brush) {
                brush = CreateSolidBrush(paletteColor(c->bg));
                paletteBrushes[c->bg] = brush;
            }

            if (brush) {
                FillRect(dc, &rc, brush);
            }
        }
    }

    for (y = 0; y < rows; ++y) {
        for (x = 0; x < columns; ++x) {
            GuiCell* c = &cells[y][x];

            if (!c->ch || c->ch == L' ') {
                continue;
            }

            rc.left = offsetX + x * cellWidth;
            rc.top = offsetY + y * cellHeight;
            rc.right = rc.left + cellWidth * (isWide(c->ch) ? 2 : 1);
            rc.bottom = rc.top + cellHeight;

            SetTextColor(dc, paletteColor(c->fg));

            ExtTextOutW(dc, rc.left, rc.top + textY, ETO_CLIPPED, &rc, &c->ch, 1, NULL);
        }
    }

    if (cursorVisible && cursorY >= 0 && cursorY < rows && cursorX >= 0 && cursorX < columns) {
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(220, 220, 220));

        if (pen) {
            HGDIOBJ oldPen = SelectObject(dc, pen);

            MoveToEx(dc, offsetX + cursorX * cellWidth, offsetY + cursorY * cellHeight + cellHeight - 2, NULL);
            LineTo(dc, offsetX + (cursorX + 1) * cellWidth, offsetY + cursorY * cellHeight + cellHeight - 2);

            if (oldPen && oldPen != HGDI_ERROR) {
                SelectObject(dc, oldPen);
            }

            DeleteObject(pen);
        }
    }

    if (oldFont) {
        SelectObject(dc, oldFont);
    }

    if (screenLockInitialized) {
        LeaveCriticalSection(&screenLock);
    }
}

static LRESULT CALLBACK windowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);

        drawWindow(dc);

        EndPaint(hwnd, &ps);
        return 0;
    }

    case WM_ERASEBKGND:
        return 1;

    case WM_SIZE:
    case WM_DISPLAYCHANGE:
        InvalidateRect(hwnd, NULL, FALSE);
        return 0;

    case WM_CLOSE:
        pushKey(27);
        return 0;

    case WM_DESTROY:
        if (screenLockInitialized) {
            EnterCriticalSection(&screenLock);
        }

        for (int i = 0; i < 256; ++i) {
            if (paletteBrushes[i]) {
                DeleteObject(paletteBrushes[i]);
                paletteBrushes[i] = NULL;
            }
        }

        if (gameFont) {
            DeleteObject(gameFont);
            gameFont = NULL;
        }

        if (screenLockInitialized) {
            LeaveCriticalSection(&screenLock);
        }

        fullscreen = 0;
        initialized = 0;
        mainWindow = NULL;

        PostQuitMessage(0);
        return 0;

    case WM_KEYDOWN:
        switch (wParam) {
        case VK_UP:
            if (pushKey(0)) {
                pushKey(72);
            }
            return 0;

        case VK_DOWN:
            if (pushKey(0)) {
                pushKey(80);
            }
            return 0;

        case VK_LEFT:
            if (pushKey(0)) {
                pushKey(75);
            }
            return 0;

        case VK_RIGHT:
            if (pushKey(0)) {
                pushKey(77);
            }
            return 0;

        case VK_ESCAPE:
            pushKey(27);
            return 0;

        case VK_F11:
            if (!(lParam & (1L << 30))) {
                guiSetFullscreen(!fullscreen);
            }
            return 0;

        default:
            break;
        }
        break;

    case WM_IME_CHAR:
        return DefWindowProcW(hwnd, msg, wParam, lParam);

    case WM_CHAR:
        if (wParam == '\r' || wParam == '\b' || wParam == '\t' || wParam == 0x7F) {
            pendingHighSurrogate = 0;
            pushKey((int)wParam);
            return 0;
        }

        if (wParam == 0xD) {
            pendingHighSurrogate = 0;
            pushKey('\r');
            return 0;
        }

        if (wParam >= 0xD800 && wParam <= 0xDBFF) {
            pendingHighSurrogate = (wchar_t)wParam;
            return 0;
        }

        if (wParam >= 0xDC00 && wParam <= 0xDFFF) {
            if (pendingHighSurrogate) {
                wchar_t pair[2] = { pendingHighSurrogate, (wchar_t)wParam };
                char bytes[8];

                pendingHighSurrogate = 0;

                int n = WideCharToMultiByte(CP_UTF8, 0, pair, 2, bytes, sizeof(bytes), NULL, NULL);

                for (int i = 0; i < n; ++i) {
                    pushKey((unsigned char)bytes[i]);
                }
            }

            return 0;
        }

        pendingHighSurrogate = 0;

        if (wParam >= 32 && wParam <= 0xFFFF) {
            wchar_t ch = (wchar_t)wParam;
            char bytes[8];

            int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, bytes, sizeof(bytes), NULL, NULL);

            for (int i = 0; i < n; ++i) {
                pushKey((unsigned char)bytes[i]);
            }
        }

        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

int guiInitialize(void)
{
    WNDCLASSW wc;
    RECT rect;

    HINSTANCE instance = GetModuleHandleW(NULL);
    int fontHeight;

    if (initialized && mainWindow && IsWindow(mainWindow)) {
        return 1;
    }

    if (mainWindow && !IsWindow(mainWindow)) {
        mainWindow = NULL;
    }

    if (!screenLockInitialized) {
        if (!InitializeCriticalSectionAndSpinCount(&screenLock, 0)) {
            return 0;
        }

        screenLockInitialized = 1;
    }

    SetProcessDPIAware();

    InterlockedExchange(&queueRead, 0);
    InterlockedExchange(&queueWrite, 0);

    EnterCriticalSection(&screenLock);

    clearCells();

    currentFg = 7;
    currentBg = 0;
    cursorVisible = 1;

    escState = 0;
    csiCount = 0;
    csiValue = 0;
    csiHasValue = 0;
    csiPrivate = 0;

    pendingHighSurrogate = 0;

    LeaveCriticalSection(&screenLock);

    fontHeight = (cellHeight * 3) / 4;

    if (fontHeight < 1) {
        fontHeight = 1;
    }

    if (!gameFont) {
        gameFont = CreateFontW(-fontHeight, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"D2Coding");
    }

    memset(&wc, 0, sizeof(wc));

    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance;
    wc.lpszClassName = L"2048EnhancedGuiWindow";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return 0;
    }

    rect.left = 0;
    rect.top = 0;
    rect.right = columns * cellWidth;
    rect.bottom = rows * cellHeight;

    AdjustWindowRect(&rect, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);

    mainWindow = CreateWindowW(wc.lpszClassName, L"2048 Enhanced", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top, NULL, NULL, instance, NULL);

    if (!mainWindow) {
        return 0;
    }

    ShowWindow(mainWindow, SW_SHOW);
    UpdateWindow(mainWindow);

    initialized = 1;

    return 1;
}

void guiSetFullscreen(int enabled)
{
    MONITORINFO monitorInfo;
    HMONITOR monitor;

    LONG_PTR previousStyle;
    LONG_PTR previousExStyle;

    if (!mainWindow || !IsWindow(mainWindow)) {
        return;
    }

    enabled = enabled ? 1 : 0;

    if (fullscreen == enabled) {
        return;
    }

    if (enabled) {
        savedPlacement.length = sizeof(WINDOWPLACEMENT);

        if (!GetWindowPlacement(mainWindow, &savedPlacement)) {
            return;
        }

        savedStyle = (DWORD)GetWindowLongPtrW(mainWindow, GWL_STYLE);
        savedExStyle = (DWORD)GetWindowLongPtrW(mainWindow, GWL_EXSTYLE);

        monitor = MonitorFromWindow(mainWindow, MONITOR_DEFAULTTONEAREST);

        memset(&monitorInfo, 0, sizeof(MONITORINFO));
        monitorInfo.cbSize = sizeof(MONITORINFO);

        if (!GetMonitorInfoW(monitor, &monitorInfo)) {
            return;
        }

        SetLastError(ERROR_SUCCESS);
        previousStyle = SetWindowLongPtrW(mainWindow, GWL_STYLE, WS_POPUP | WS_VISIBLE);

        if (previousStyle == 0 && GetLastError() != ERROR_SUCCESS) {
            return;
        }

        SetLastError(ERROR_SUCCESS);
        previousExStyle = SetWindowLongPtrW(mainWindow, GWL_EXSTYLE, savedExStyle & ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_STATICEDGE));

        if (previousExStyle == 0 && GetLastError() != ERROR_SUCCESS) {
            SetWindowLongPtrW(mainWindow, GWL_STYLE, savedStyle);
            return;
        }

        if (!SetWindowPos(mainWindow, HWND_TOP, monitorInfo.rcMonitor.left, monitorInfo.rcMonitor.top, monitorInfo.rcMonitor.right - monitorInfo.rcMonitor.left, monitorInfo.rcMonitor.bottom - monitorInfo.rcMonitor.top, SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW)) {
            SetWindowLongPtrW(mainWindow, GWL_STYLE, savedStyle);
            SetWindowLongPtrW(mainWindow, GWL_EXSTYLE, savedExStyle);
            SetWindowPlacement(mainWindow, &savedPlacement);
            SetWindowPos(mainWindow, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            return;
        }

        fullscreen = 1;
    }
    else {
        SetLastError(ERROR_SUCCESS);
        previousStyle = SetWindowLongPtrW(mainWindow, GWL_STYLE, savedStyle);

        if (previousStyle == 0 && GetLastError() != ERROR_SUCCESS) {
            return;
        }

        SetLastError(ERROR_SUCCESS);
        previousExStyle = SetWindowLongPtrW(mainWindow, GWL_EXSTYLE, savedExStyle);

        if (previousExStyle == 0 && GetLastError() != ERROR_SUCCESS) {
            return;
        }

        savedPlacement.length = sizeof(WINDOWPLACEMENT);

        if (!SetWindowPlacement(mainWindow, &savedPlacement)) {
            return;
        }

        if (!SetWindowPos(mainWindow, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW)) {
            return;
        }

        fullscreen = 0;
    }

    InvalidateRect(mainWindow, NULL, FALSE);
    UpdateWindow(mainWindow);
}

void guiSetScreenSize(int cols, int rowCount, int cw, int ch)
{
    RECT rect;
    DWORD style;
    HFONT newFont;
    HFONT oldFont;
    int fontHeight;

    if (cols < 40) {
        cols = 40;
    }

    if (cols > GUI_MAX_COLS) {
        cols = GUI_MAX_COLS;
    }

    if (rowCount < 18) {
        rowCount = 18;
    }

    if (rowCount > GUI_MAX_ROWS) {
        rowCount = GUI_MAX_ROWS;
    }

    if (cw < 1) {
        cw = 1;
    }

    if (cw > 128) {
        cw = 128;
    }

    if (ch < 1) {
        ch = 1;
    }

    if (ch > 128) {
        ch = 128;
    }

    fontHeight = (ch * 3) / 4;

    if (fontHeight < 1) {
        fontHeight = 1;
    }

    newFont = CreateFontW(-fontHeight, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, FIXED_PITCH | FF_MODERN, L"D2Coding");

    if (screenLockInitialized) {
        EnterCriticalSection(&screenLock);
    }

    columns = cols;
    rows = rowCount;
    cellWidth = cw;
    cellHeight = ch;

    if (newFont) {
        oldFont = gameFont;
        gameFont = newFont;

        if (oldFont) {
            DeleteObject(oldFont);
        }
    }

    clearCells();

    if (screenLockInitialized) {
        LeaveCriticalSection(&screenLock);
    }

    if (mainWindow && !fullscreen) {
        style = (DWORD)GetWindowLongPtrW(mainWindow, GWL_STYLE);

        rect.left = 0;
        rect.top = 0;
        rect.right = columns * cellWidth;
        rect.bottom = rows * cellHeight;

        AdjustWindowRect(&rect, style, FALSE);

        SetWindowPos(mainWindow, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    if (mainWindow) {
        InvalidateRect(mainWindow, NULL, FALSE);
        UpdateWindow(mainWindow);
    }
}

void guiClear(void)
{
    if (screenLockInitialized) {
        EnterCriticalSection(&screenLock);
    }

    clearCells();

    if (screenLockInitialized) {
        LeaveCriticalSection(&screenLock);
    }

    if (mainWindow) {
        InvalidateRect(mainWindow, NULL, FALSE);
    }
}

void guiMoveCursor(int x, int y)
{
    if (screenLockInitialized) {
        EnterCriticalSection(&screenLock);
    }

    if (x < 0) {
        x = 0;
    }

    if (y < 0) {
        y = 0;
    }

    if (x >= columns) {
        x = columns - 1;
    }

    if (y >= rows) {
        y = rows - 1;
    }

    cursorX = x;
    cursorY = y;

    if (screenLockInitialized) {
        LeaveCriticalSection(&screenLock);
    }

    if (mainWindow) {
        InvalidateRect(mainWindow, NULL, FALSE);
    }
}

void guiSetCursorVisible(int visible)
{
    if (screenLockInitialized) {
        EnterCriticalSection(&screenLock);
    }

    cursorVisible = visible ? 1 : 0;

    if (screenLockInitialized) {
        LeaveCriticalSection(&screenLock);
    }

    if (mainWindow) {
        InvalidateRect(mainWindow, NULL, FALSE);
    }
}

void guiWriteBytes(const char* text, size_t length)
{
    int needed;
    int converted;
    wchar_t* wide;

    if (!text || !length || length > INT_MAX) {
        return;
    }

    needed = MultiByteToWideChar(CP_UTF8, 0, text, (int)length, NULL, 0);

    if (needed <= 0 || (size_t)needed >= (size_t)-1 / sizeof(wchar_t)) {
        return;
    }

    wide = (wchar_t*)malloc(((size_t)needed + 1) * sizeof(wchar_t));

    if (!wide) {
        return;
    }

    converted = MultiByteToWideChar(CP_UTF8, 0, text, (int)length, wide, needed);

    if (converted != needed) {
        free(wide);
        return;
    }

    wide[needed] = 0;

    feedWide(wide);

    free(wide);
}

int guiPrintf(const char* format, ...)
{
    va_list args;
    int needed;
    int written;
    char* buffer;

    if (!format) {
        return -1;
    }

    va_start(args, format);
    needed = _vscprintf(format, args);
    va_end(args);

    if (needed < 0) {
        return needed;
    }

    buffer = (char*)malloc((size_t)needed + 1);

    if (!buffer) {
        return -1;
    }

    va_start(args, format);
    written = vsnprintf_s(buffer, (size_t)needed + 1, _TRUNCATE, format, args);
    va_end(args);

    if (written < 0) {
        free(buffer);
        return -1;
    }

    guiWriteBytes(buffer, (size_t)written);

    free(buffer);

    return written;
}

int guiGetch(void)
{
    MSG msg;
    int key;
    BOOL result;

    for (;;) {
        key = popKey();

        if (key >= 0) {
            return key;
        }

        if (!mainWindow || !IsWindow(mainWindow)) {
            return 27;
        }

        result = GetMessageW(&msg, NULL, 0, 0);

        if (result <= 0) {
            return 27;
        }

        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

int guiKeyAvailable(void)
{
    MSG msg;

    if (!mainWindow || !IsWindow(mainWindow)) {
        return InterlockedCompareExchange(&queueWrite, 0, 0) != InterlockedCompareExchange(&queueRead, 0, 0);
    }

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            pushKey(27);
            break;
        }

        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return InterlockedCompareExchange(&queueWrite, 0, 0) != InterlockedCompareExchange(&queueRead, 0, 0);
}

static LRESULT CALLBACK promptProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
        PromptState* st = (PromptState*)cs->lpCreateParams;
        HWND confirmButton;
        HWND cancelButton;

        if (!st) {
            return -1;
        }

        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);

        st->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL, 16, 42, 320, 26, hwnd, (HMENU)(INT_PTR)101, cs->hInstance, NULL);

        confirmButton = CreateWindowW(L"BUTTON", L"확인", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON, 190, 82, 68, 28, hwnd, (HMENU)(INT_PTR)IDOK, cs->hInstance, NULL);

        cancelButton = CreateWindowW(L"BUTTON", L"취소", WS_CHILD | WS_VISIBLE | WS_TABSTOP, 268, 82, 68, 28, hwnd, (HMENU)(INT_PTR)IDCANCEL, cs->hInstance, NULL);

        if (!st->edit || !confirmButton || !cancelButton) {
            return -1;
        }

        SendMessageW(st->edit, WM_SETFONT, (WPARAM)GetStockObject(DEFAULT_GUI_FONT), TRUE);

        SetFocus(st->edit);

        return 0;
    }

    case WM_KEYDOWN:
        if (wp == VK_RETURN) {
            SendMessageW(hwnd, WM_COMMAND, IDOK, 0);
            return 0;
        }

        if (wp == VK_ESCAPE) {
            SendMessageW(hwnd, WM_COMMAND, IDCANCEL, 0);
            return 0;
        }
        break;

    case WM_COMMAND:
        if (LOWORD(wp) == IDOK || LOWORD(wp) == IDCANCEL) {
            PromptState* st = (PromptState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

            if (!st) {
                return 0;
            }

            st->accepted = LOWORD(wp) == IDOK;

            if (st->accepted && st->edit && IsWindow(st->edit)) {
                int capacity = st->capacity > INT_MAX ? INT_MAX : (int)st->capacity;

                GetWindowTextW(st->edit, st->output, capacity);
                st->output[st->capacity - 1] = 0;
            }

            st->done = 1;

            DestroyWindow(hwnd);

            return 0;
        }
        break;

    case WM_CLOSE: {
        PromptState* st = (PromptState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

        if (st) {
            st->done = 1;
            st->accepted = 0;
        }

        DestroyWindow(hwnd);

        return 0;
    }

    case WM_DESTROY: {
        PromptState* st = (PromptState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

        if (st && !st->done) {
            st->done = 1;
            st->accepted = 0;
        }

        return 0;
    }
    }

    return DefWindowProcW(hwnd, msg, wp, lp);
}

int guiPromptText(const wchar_t* prompt, wchar_t* buffer, size_t capacity)
{
    WNDCLASSW wc;
    HWND dlg;
    MSG msg;

    RECT r = { 0, 0, 360, 145 };
    HINSTANCE inst = GetModuleHandleW(NULL);

    PromptState state;
    int messageResult;
    int quitReceived = 0;
    int quitCode = 0;

    if (!buffer || capacity == 0 || !mainWindow || !IsWindow(mainWindow)) {
        return 0;
    }

    memset(&wc, 0, sizeof(wc));

    wc.lpfnWndProc = promptProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"2048EnhancedPrompt";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return 0;
    }

    memset(&state, 0, sizeof(state));

    state.output = buffer;
    state.capacity = capacity;

    buffer[0] = 0;

    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);

    dlg = CreateWindowW(wc.lpszClassName, prompt ? prompt : L"입력", WS_CAPTION | WS_SYSMENU, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, mainWindow, NULL, inst, &state);

    if (!dlg) {
        return 0;
    }

    EnableWindow(mainWindow, FALSE);

    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);

    while (!state.done) {
        messageResult = (int)GetMessageW(&msg, NULL, 0, 0);

        if (messageResult == -1) {
            break;
        }

        if (messageResult == 0) {
            quitReceived = 1;
            quitCode = (int)msg.wParam;
            break;
        }

        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    if (!state.done) {
        state.done = 1;
        state.accepted = 0;
    }

    if (IsWindow(dlg)) {
        DestroyWindow(dlg);
    }

    if (mainWindow && IsWindow(mainWindow)) {
        EnableWindow(mainWindow, TRUE);
        SetForegroundWindow(mainWindow);
    }

    if (quitReceived) {
        PostQuitMessage(quitCode);
    }

    return state.accepted;
}