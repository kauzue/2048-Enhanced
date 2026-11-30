#pragma once

#include <stddef.h>
#include <stdarg.h>
#include <wchar.h>

void feedWide(const wchar_t* text);
int guiInitialize(void);
void guiSetScreenSize(int columns, int rows, int cellWidth, int cellHeight);
void guiSetFullscreen(int enabled);

void guiClear(void);
void guiMoveCursor(int x, int y);
void guiSetCursorVisible(int visible);
void guiWriteBytes(const char* text, size_t length);
int guiPrintf(const char* format, ...);
int guiGetch(void);
int guiKeyAvailable(void);
int guiPromptText(const wchar_t* prompt, wchar_t* buffer, size_t capacity);