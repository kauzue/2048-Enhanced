#pragma once

#include <stddef.h>
#include <stdarg.h>
#include <wchar.h>

int guiInitialize(void);
void guiSetScreenSize(int columns, int rows, int cellWidth, int cellHeight);
void guiSetFullscreen(int enabled);
int guiIsFullscreen(void);

void guiClear(void);
void guiMoveCursor(int x, int y);
void guiSetCursorVisible(int visible);
void guiWriteWide(const wchar_t* text);
void guiWriteBytes(const char* text, size_t length);
int guiPrintf(const char* format, ...);
int guiGetch(void);
int guiKeyAvailable(void);
int guiPromptText(const wchar_t* prompt, wchar_t* buffer, size_t capacity);
void guiSystem(const char* command);
int guiGetColumns(void);
int guiGetRows(void);