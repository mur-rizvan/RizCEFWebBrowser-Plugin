// Copyright 2025 Riz. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Windows/WindowsHWrapper.h"

// Структуры IPC (совместимые с CEF_RenderService)
// Примечание: API макросы не используются для структур - они нужны только для классов/функций
#pragma pack(push, 1)

struct FRizCEFIPCMessageHeader
{
	uint32 MessageId;      // Уникальный ID сообщения
	uint32 MessageType;    // Тип сообщения
	uint32 BrowserId;      // ID браузера (0-7)
	uint32 DataSize;       // Размер данных после заголовка
	uint64 Timestamp;      // Временная метка
};

enum class ERizCEFIPCMessageType : uint32
{
	// Команды от UE к CEF Service
	CMD_INIT = 1,
	CMD_CREATE_BROWSER,
	CMD_LOAD_URL,
	CMD_GET_FRAME_TEXTURE,
	CMD_EXECUTE_JAVASCRIPT,
	CMD_SHUTDOWN,
	
	// Ответы от CEF Service к UE
	RESPONSE_OK,
	RESPONSE_ERROR,
	RESPONSE_TEXTURE_HANDLE,
	
	// События от CEF Service к UE
	EVENT_FRAME_READY
};

// Сообщение: Создать браузер
struct FRizCEFCreateBrowserMessage
{
	FRizCEFIPCMessageHeader Header;
	int32 Width;
	int32 Height;
	wchar_t InitialUrl[512]; // Максимум 512 символов (wchar_t для совместимости с CEF_RenderService)
};

// Сообщение: Загрузить URL
struct FRizCEFLoadUrlMessage
{
	FRizCEFIPCMessageHeader Header;
	wchar_t Url[512]; // wchar_t для совместимости с CEF_RenderService
	bool bIsFileUrl;
};

// Сообщение: Получить текстуру кадра
struct FRizCEFGetFrameTextureMessage
{
	FRizCEFIPCMessageHeader Header;
	bool bWaitForFrame;
	uint32 TimeoutMs;
};

// Сообщение: Выполнить JavaScript
struct FRizCEFExecuteJavaScriptMessage
{
	FRizCEFIPCMessageHeader Header;
	wchar_t Script[4096];  // До 4096 символов JavaScript кода
};

// Сообщение: Ответ с HANDLE текстуры
struct FRizCEFTextureHandleResponse
{
	FRizCEFIPCMessageHeader Header;
	void* TextureHandle;    // HANDLE из CEF процесса
	int32 Width;
	int32 Height;
	uint64 FrameId;
	uint32 Format;         // DXGI_FORMAT
	bool bHasAlpha;
};

// Сообщение: Ответ OK/Error
struct FRizCEFResponseMessage
{
	FRizCEFIPCMessageHeader Header;
	bool bSuccess;
	wchar_t ErrorMessage[256]; // wchar_t для совместимости с CEF_RenderService
};

#pragma pack(pop)

