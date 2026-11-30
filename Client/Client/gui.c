#define _CRT_SECURE_NO_WARNINGS

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <stdarg.h>
#include <stdint.h>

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

static PromptState promptState;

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

    if (index < 0) index = 0;
    if (index > 255) index = 255;
    if (index < 16) return basic[index];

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

static void lockScreen(void) { if (screenLockInitialized) EnterCriticalSection(&screenLock); }
static void unlockScreen(void) { if (screenLockInitialized) LeaveCriticalSection(&screenLock); }

static void pushKey(int key)
{
    LONG w = InterlockedCompareExchange(&queueWrite, 0, 0);
    LONG r = InterlockedCompareExchange(&queueRead, 0, 0);

    if (w - r >= GUI_QUEUE_SIZE - 8) return;

    keyQueue[w % GUI_QUEUE_SIZE] = key;
    InterlockedExchange(&queueWrite, w + 1);
}

static int popKey(void)
{
    LONG r = InterlockedCompareExchange(&queueRead, 0, 0);
    LONG w = InterlockedCompareExchange(&queueWrite, 0, 0);

    int value;

    if (r == w) return -1;

    value = keyQueue[r % GUI_QUEUE_SIZE];
    InterlockedExchange(&queueRead, r + 1);

    return value;
}

static int isWide(wchar_t ch)
{
    return (ch >= 0x1100 && ch <= 0x11FF) ||
        (ch >= 0x2E80 && ch <= 0xA4CF) ||
        (ch >= 0xAC00 && ch <= 0xD7A3) ||
        (ch >= 0xF900 && ch <= 0xFAFF) ||
        (ch >= 0xFE10 && ch <= 0xFE6F) ||
        (ch >= 0xFF01 && ch <= 0xFF60);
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

static void putChar(wchar_t ch)
{
    int width;

    if (ch == L'\r') {
        cursorX = 0;
        return;
    }

    if (ch == L'\n') {
        cursorX = 0;
        if (cursorY < rows - 1) cursorY++;
        return;
    }

    if (ch == L'\b') {
        if (cursorX > 0) cursorX--;
        return;
    }

    if (ch == L'\t') {
        cursorX = (cursorX + 4) & ~3;
        return;
    }

    if (ch < 32) return;

    width = isWide(ch) ? 2 : 1;

    if (cursorX >= columns) {
        cursorX = 0;
        if (cursorY < rows - 1) cursorY++;
    }

    if (cursorY < 0 || cursorY >= GUI_MAX_ROWS ||
        cursorX < 0 || cursorX >= GUI_MAX_COLS) return;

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
    int p0 = csiCount > 0 ? csiParams[0] : 0;

    if (finalChar == L'H' || finalChar == L'f') {
        cursorY = (csiCount > 0 && csiParams[0] > 0 ? csiParams[0] : 1) - 1;
        cursorX = (csiCount > 1 && csiParams[1] > 0 ? csiParams[1] : 1) - 1;

        if (cursorY >= rows) cursorY = rows - 1;
        if (cursorX >= columns) cursorX = columns - 1;
        if (cursorY < 0) cursorY = 0;
        if (cursorX < 0) cursorX = 0;
    }
    else if (finalChar == L'J' && (p0 == 2 || p0 == 0)) {
        if (p0 == 2) {
            clearCells();
        }
        else {
            int y;
            int x;

            for (y = cursorY; y < rows; ++y) {
                for (x = (y == cursorY ? cursorX : 0); x < columns; ++x) {
                    cells[y][x].ch = L' ';
                    cells[y][x].fg = currentFg;
                    cells[y][x].bg = currentBg;
                }
            }
        }
    }
    else if (finalChar == L'K') {
        int x;
        int begin = p0 == 2 ? 0 : cursorX;

        if (cursorY >= 0 && cursorY < rows) {
            for (x = begin; x < columns; ++x) {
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
            else if (v == 39) currentFg = 7;
            else if (v == 49) currentBg = 0;
            else if (v == 38 && i + 2 < csiCount && csiParams[i + 1] == 5) {
                currentFg = (unsigned char)csiParams[i + 2];
                i += 2;
            }
            else if (v == 48 && i + 2 < csiCount && csiParams[i + 1] == 5) {
                currentBg = (unsigned char)csiParams[i + 2];
                i += 2;
            }
            else if (v >= 30 && v <= 37) currentFg = (unsigned char)(v - 30);
            else if (v >= 90 && v <= 97) currentFg = (unsigned char)(v - 90 + 8);
            else if (v >= 40 && v <= 47) currentBg = (unsigned char)(v - 40);
            else if (v >= 100 && v <= 107) currentBg = (unsigned char)(v - 100 + 8);
        }
    }
    else if ((finalChar == L'l' || finalChar == L'h') && csiPrivate) {
        cursorVisible = finalChar == L'h';
    }
}

static void feedWide(const wchar_t* text)
{
    const wchar_t* p;

    if (!text) return;

    lockScreen();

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
                escState = 0;
            }
        }
        else {
            if (ch >= L'0' && ch <= L'9') {
                csiValue = csiValue * 10 + (int)(ch - L'0');
                csiHasValue = 1;
            }
            else if (ch == L';') {
                if (csiCount < 8) csiParams[csiCount++] = csiHasValue ? csiValue : 0;
                csiValue = 0;
                csiHasValue = 0;
            }
            else if (ch == L'?') {
                csiPrivate = 1;
            }
            else {
                if (csiCount < 8) csiParams[csiCount++] = csiHasValue ? csiValue : 0;
                executeCsi(ch);
                escState = 0;
            }
        }
    }

    unlockScreen();

    if (mainWindow) InvalidateRect(mainWindow, NULL, FALSE);
}

static void drawWindow(HDC dc)
{
    int x;
    int y;
    int offsetX;
    int offsetY;
    int contentWidth;
    int contentHeight;

    RECT clientRect;
    RECT rc;

    HBRUSH brush;
    HGDIOBJ oldFont = NULL;

    if (!mainWindow) return;

    lockScreen();

    GetClientRect(mainWindow, &clientRect);

    brush = CreateSolidBrush(RGB(0, 0, 0));
    FillRect(dc, &clientRect, brush);
    DeleteObject(brush);

    contentWidth = columns * cellWidth;
    contentHeight = rows * cellHeight;

    offsetX = (clientRect.right - contentWidth) / 2;
    offsetY = (clientRect.bottom - contentHeight) / 2;

    if (offsetX < 0) offsetX = 0;
    if (offsetY < 0) offsetY = 0;

    SetBkMode(dc, TRANSPARENT);

    if (gameFont) oldFont = SelectObject(dc, gameFont);

    for (y = 0; y < rows; ++y) {
        for (x = 0; x < columns; ++x) {
            GuiCell* c = &cells[y][x];

            rc.left = offsetX + x * cellWidth;
            rc.top = offsetY + y * cellHeight;
            rc.right = rc.left + cellWidth;
            rc.bottom = rc.top + cellHeight;

            brush = CreateSolidBrush(paletteColor(c->bg));
            FillRect(dc, &rc, brush);
            DeleteObject(brush);
        }
    }

    for (y = 0; y < rows; ++y) {
        for (x = 0; x < columns; ++x) {
            GuiCell* c = &cells[y][x];

            if (c->ch && c->ch != L' ') {
                SetTextColor(dc, paletteColor(c->fg));
                TextOutW(dc, offsetX + x * cellWidth, offsetY + y * cellHeight, &c->ch, 1);
            }
        }
    }

    if (cursorVisible && cursorY >= 0 && cursorY < rows && cursorX >= 0 && cursorX < columns) {
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(220, 220, 220));
        HGDIOBJ oldPen = SelectObject(dc, pen);

        MoveToEx(dc, offsetX + cursorX * cellWidth,
            offsetY + cursorY * cellHeight + cellHeight - 2, NULL);

        LineTo(dc, offsetX + (cursorX + 1) * cellWidth,
            offsetY + cursorY * cellHeight + cellHeight - 2);

        SelectObject(dc, oldPen);
        DeleteObject(pen);
    }

    if (oldFont) SelectObject(dc, oldFont);

    unlockScreen();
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
    case WM_MOVE:
    case WM_DISPLAYCHANGE:
        InvalidateRect(hwnd, NULL, TRUE);
        return 0;

    case WM_CLOSE:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        fullscreen = 0;
        mainWindow = NULL;
        PostQuitMessage(0);
        return 0;

    case WM_KEYDOWN:
        switch (wParam) {
        case VK_UP:    pushKey(0); pushKey(72); return 0;
        case VK_DOWN:  pushKey(0); pushKey(80); return 0;
        case VK_LEFT:  pushKey(0); pushKey(75); return 0;
        case VK_RIGHT: pushKey(0); pushKey(77); return 0;
        case VK_RETURN: pushKey('\r'); return 0;
        case VK_ESCAPE: pushKey(27); return 0;
        case VK_BACK: pushKey(8); return 0;
        case VK_DELETE: pushKey(127); return 0;
        case VK_F11: guiSetFullscreen(!fullscreen); return 0;
        default: break;
        }
        break;

    case WM_IME_CHAR:
        if (wParam >= 32 && wParam <= 0xFFFF) {
            wchar_t ch = (wchar_t)wParam;
            char bytes[8];

            int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, bytes, sizeof(bytes), NULL, NULL);

            for (int i = 0; i < n; ++i) pushKey((unsigned char)bytes[i]);
        }
        return 0;

    case WM_CHAR:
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

                for (int i = 0; i < n; ++i) pushKey((unsigned char)bytes[i]);
            }

            return 0;
        }

        pendingHighSurrogate = 0;

        if (wParam >= 32 && wParam <= 0xFFFF) {
            wchar_t ch = (wchar_t)wParam;
            char bytes[8];

            int n = WideCharToMultiByte(CP_UTF8, 0, &ch, 1, bytes, sizeof(bytes), NULL, NULL);

            for (int i = 0; i < n; ++i) pushKey((unsigned char)bytes[i]);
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

    if (initialized) return 1;

    SetProcessDPIAware();

    InitializeCriticalSection(&screenLock);
    screenLockInitialized = 1;

    memset(&wc, 0, sizeof(wc));

    wc.lpfnWndProc = windowProc;
    wc.hInstance = instance;
    wc.lpszClassName = L"2048EnhancedGuiWindow";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);

    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        DeleteCriticalSection(&screenLock);
        screenLockInitialized = 0;
        return 0;
    }

    gameFont = CreateFontW(-cellHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_DONTCARE, L"맑은 고딕");

    lockScreen();
    clearCells();
    unlockScreen();

    rect.left = 0;
    rect.top = 0;
    rect.right = columns * cellWidth;
    rect.bottom = rows * cellHeight;

    AdjustWindowRect(&rect, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);

    mainWindow = CreateWindowW(wc.lpszClassName, L"2048 Enhanced",
        WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
        CW_USEDEFAULT, CW_USEDEFAULT, rect.right - rect.left, rect.bottom - rect.top,
        NULL, NULL, instance, NULL);

    if (!mainWindow) {
        if (gameFont) {
            DeleteObject(gameFont);
            gameFont = NULL;
        }

        DeleteCriticalSection(&screenLock);
        screenLockInitialized = 0;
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

    DWORD style;
    DWORD exStyle;

    if (!mainWindow) return;

    enabled = enabled ? 1 : 0;

    if (fullscreen == enabled) return;

    if (enabled) {
        savedPlacement.length = sizeof(WINDOWPLACEMENT);

        if (!GetWindowPlacement(mainWindow, &savedPlacement)) return;

        savedStyle = (DWORD)GetWindowLongPtrW(mainWindow, GWL_STYLE);
        savedExStyle = (DWORD)GetWindowLongPtrW(mainWindow, GWL_EXSTYLE);

        monitor = MonitorFromWindow(mainWindow, MONITOR_DEFAULTTONEAREST);

        memset(&monitorInfo, 0, sizeof(MONITORINFO));
        monitorInfo.cbSize = sizeof(MONITORINFO);

        if (!GetMonitorInfoW(monitor, &monitorInfo)) return;

        style = WS_POPUP | WS_VISIBLE;

        exStyle = savedExStyle & ~(WS_EX_DLGMODALFRAME | WS_EX_WINDOWEDGE |
            WS_EX_CLIENTEDGE | WS_EX_STATICEDGE);

        SetWindowLongPtrW(mainWindow, GWL_STYLE, (LONG_PTR)style);
        SetWindowLongPtrW(mainWindow, GWL_EXSTYLE, (LONG_PTR)exStyle);

        fullscreen = 1;

        SetWindowPos(mainWindow, HWND_TOP,
            monitorInfo.rcMonitor.left, monitorInfo.rcMonitor.top,
            monitorInfo.rcMonitor.right - monitorInfo.rcMonitor.left,
            monitorInfo.rcMonitor.bottom - monitorInfo.rcMonitor.top,
            SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    }
    else {
        SetWindowLongPtrW(mainWindow, GWL_STYLE, (LONG_PTR)savedStyle);
        SetWindowLongPtrW(mainWindow, GWL_EXSTYLE, (LONG_PTR)savedExStyle);

        savedPlacement.length = sizeof(WINDOWPLACEMENT);
        SetWindowPlacement(mainWindow, &savedPlacement);

        SetWindowPos(mainWindow, NULL, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER |
            SWP_NOACTIVATE | SWP_FRAMECHANGED | SWP_SHOWWINDOW);

        fullscreen = 0;
    }

    InvalidateRect(mainWindow, NULL, TRUE);
    UpdateWindow(mainWindow);
}

int guiIsFullscreen(void) { return fullscreen; }

void guiSetScreenSize(int cols, int rowCount, int cw, int ch)
{
    RECT rect;
    DWORD style;
    HFONT newFont;

    if (cols < 40) cols = 40;
    if (cols > GUI_MAX_COLS) cols = GUI_MAX_COLS;
    if (rowCount < 18) rowCount = 18;
    if (rowCount > GUI_MAX_ROWS) rowCount = GUI_MAX_ROWS;
    if (cw < 1) cw = 1;
    if (ch < 1) ch = 1;

    newFont = CreateFontW(-ch, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        CLEARTYPE_QUALITY, FIXED_PITCH | FF_DONTCARE, L"맑은 고딕");

    lockScreen();

    columns = cols;
    rows = rowCount;
    cellWidth = cw;
    cellHeight = ch;

    if (newFont) {
        HFONT oldFont = gameFont;
        gameFont = newFont;
        if (oldFont) DeleteObject(oldFont);
    }

    clearCells();
    unlockScreen();

    if (mainWindow && !fullscreen) {
        style = (DWORD)GetWindowLongPtrW(mainWindow, GWL_STYLE);

        rect.left = 0;
        rect.top = 0;
        rect.right = columns * cellWidth;
        rect.bottom = rows * cellHeight;

        AdjustWindowRect(&rect, style, FALSE);

        SetWindowPos(mainWindow, NULL, 0, 0, rect.right - rect.left, rect.bottom - rect.top,
            SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }

    if (mainWindow) {
        InvalidateRect(mainWindow, NULL, TRUE);
        UpdateWindow(mainWindow);
    }
}

void guiClear(void)
{
    lockScreen();
    clearCells();
    unlockScreen();

    if (mainWindow) InvalidateRect(mainWindow, NULL, FALSE);
}

void guiMoveCursor(int x, int y)
{
    lockScreen();

    if (x < 0) x = 0;
    if (y < 0) y = 0;
    if (x >= columns) x = columns - 1;
    if (y >= rows) y = rows - 1;

    cursorX = x;
    cursorY = y;

    unlockScreen();

    if (mainWindow) InvalidateRect(mainWindow, NULL, FALSE);
}

void guiSetCursorVisible(int visible)
{
    lockScreen();
    cursorVisible = visible ? 1 : 0;
    unlockScreen();

    if (mainWindow) InvalidateRect(mainWindow, NULL, FALSE);
}

void guiWriteWide(const wchar_t* text) { feedWide(text); }

void guiWriteBytes(const char* text, size_t length)
{
    int needed;
    wchar_t* wide;

    if (!text || !length) return;

    needed = MultiByteToWideChar(CP_UTF8, 0, text, (int)length, NULL, 0);
    if (needed <= 0) return;

    wide = (wchar_t*)malloc((needed + 1) * sizeof(wchar_t));
    if (!wide) return;

    MultiByteToWideChar(CP_UTF8, 0, text, (int)length, wide, needed);
    wide[needed] = 0;

    feedWide(wide);
    free(wide);
}

int guiPrintf(const char* format, ...)
{
    va_list args;
    int needed;
    char* buffer;

    va_start(args, format);
    needed = _vscprintf(format, args);
    va_end(args);

    if (needed < 0) return needed;

    buffer = (char*)malloc((size_t)needed + 1);
    if (!buffer) return -1;

    va_start(args, format);
    vsnprintf_s(buffer, (size_t)needed + 1, _TRUNCATE, format, args);
    va_end(args);

    guiWriteBytes(buffer, (size_t)needed);
    free(buffer);

    return needed;
}

int guiGetch(void)
{
    MSG msg;
    int key;

    for (;;) {
        key = popKey();

        if (key >= 0) return key;
        if (!mainWindow) return 27;
        if (GetMessageW(&msg, NULL, 0, 0) <= 0) return 27;

        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
}

int guiKeyAvailable(void)
{
    MSG msg;

    if (!mainWindow) return 0;

    while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            pushKey(27);
            continue;
        }

        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    return InterlockedCompareExchange(&queueWrite, 0, 0) !=
        InterlockedCompareExchange(&queueRead, 0, 0);
}

int guiGetColumns(void) { return columns; }
int guiGetRows(void) { return rows; }

void guiSystem(const char* command)
{
    if (command && strcmp(command, "cls") == 0) guiClear();
}

static LRESULT CALLBACK promptProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_CREATE: {
        CREATESTRUCTW* cs = (CREATESTRUCTW*)lp;
        PromptState* st = (PromptState*)cs->lpCreateParams;

        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)st);

        st->edit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            16, 42, 320, 26, hwnd, (HMENU)(INT_PTR)101, cs->hInstance, NULL);

        CreateWindowW(L"BUTTON", L"확인",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
            190, 82, 68, 28, hwnd, (HMENU)(INT_PTR)IDOK, cs->hInstance, NULL);

        CreateWindowW(L"BUTTON", L"취소",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            268, 82, 68, 28, hwnd, (HMENU)(INT_PTR)IDCANCEL, cs->hInstance, NULL);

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

            st->accepted = LOWORD(wp) == IDOK;

            if (st->accepted) {
                GetWindowTextW(st->edit, st->output, (int)st->capacity);
            }

            st->done = 1;
            DestroyWindow(hwnd);
            return 0;
        }
        break;

    case WM_CLOSE: {
        PromptState* st = (PromptState*)GetWindowLongPtrW(hwnd, GWLP_USERDATA);

        st->done = 1;
        st->accepted = 0;

        DestroyWindow(hwnd);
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

    if (!buffer || capacity == 0 || !mainWindow) return 0;

    memset(&wc, 0, sizeof(wc));

    wc.lpfnWndProc = promptProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"2048EnhancedPrompt";
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);

    RegisterClassW(&wc);

    memset(&promptState, 0, sizeof(promptState));

    promptState.output = buffer;
    promptState.capacity = capacity;
    buffer[0] = 0;

    AdjustWindowRect(&r, WS_CAPTION | WS_SYSMENU, FALSE);

    dlg = CreateWindowW(wc.lpszClassName, prompt ? prompt : L"입력",
        WS_CAPTION | WS_SYSMENU,
        CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
        mainWindow, NULL, inst, &promptState);

    if (!dlg) return 0;

    EnableWindow(mainWindow, FALSE);

    ShowWindow(dlg, SW_SHOW);
    UpdateWindow(dlg);

    while (!promptState.done && GetMessageW(&msg, NULL, 0, 0) > 0) {
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    EnableWindow(mainWindow, TRUE);
    SetForegroundWindow(mainWindow);

    return promptState.accepted;
}