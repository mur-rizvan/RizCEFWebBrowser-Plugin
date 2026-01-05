// Copyright 2025 Riz. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "RizCEFWebBrowserCore.h" // Для определения RIZCEFWEB_BROWSERCORE_API
#include "RizCEFIPCMessage.h"
#include "HAL/Runnable.h"
#include "HAL/ThreadSafeBool.h"
#include "Containers/Queue.h"
#include "Containers/Map.h"
#include "Windows/WindowsHWrapper.h"

// Класс IPC клиента для связи с CEF_RenderService
class RIZCEFWEB_BROWSERCORE_API FRizCEFIPCClient : public FRunnable
{
public:
	FRizCEFIPCClient();
	virtual ~FRizCEFIPCClient();
	
	// FRunnable interface
	virtual uint32 Run() override;
	virtual void Stop() override;
	virtual void Exit() override;
	
	// Подключиться к CEF сервису
	bool Connect(const FString& PipeName = TEXT("\\\\.\\pipe\\CEF_RenderService"));
	void Disconnect();
	bool IsConnected() const { return PipeHandle != INVALID_HANDLE_VALUE; } // Не проверяем bRunning, так как поток может быть отключен
	
	// Отправить команду
	bool SendInit();
	bool SendCreateBrowser(int32 BrowserId, int32 Width, int32 Height, const FString& InitialUrl = TEXT(""));
	bool SendLoadURL(int32 BrowserId, const FString& URL);
	bool SendGetFrameTexture(int32 BrowserId, FRizCEFTextureHandleResponse& Response);
	bool SendExecuteJavaScript(int32 BrowserId, const FString& JavaScript);
	bool SendShutdown();
	
	// Callback для событий
	DECLARE_DELEGATE_OneParam(FOnFrameReady, int32 /* BrowserId */);
	FOnFrameReady OnFrameReady;
	
	// ШАГ 5: Получить последний полученный ответ с текстурой (если есть)
	bool GetLastTextureResponse(int32 BrowserId, FRizCEFTextureHandleResponse& OutResponse);
	
private:
	// Внутренние методы
	bool SendMessage(const void* Data, uint32 Size);
	bool ReceiveMessage(TArray<uint8>& OutData);
	uint32 GenerateMessageId();
	
	// Поток
	FRunnableThread* Thread;
	FThreadSafeBool bRunning;
	FThreadSafeBool bStopRequested;
	
	// IPC
	HANDLE PipeHandle;
	FString CurrentPipeName;
	FCriticalSection PipeCriticalSection;
	
	// Счетчик сообщений
	uint32 NextMessageId;
	FCriticalSection MessageIdCriticalSection;
	
	// ШАГ 5: Хранилище последних ответов с текстурами (по BrowserId)
	TMap<int32, FRizCEFTextureHandleResponse> LastTextureResponses;
	FCriticalSection TextureResponseCriticalSection;
	
	// Кэш синхронных ответов (RESPONSE_OK, RESPONSE_ERROR) по MessageId
	// Используется для решения race condition: фоновый поток может прочитать ответ раньше синхронного кода
	TMap<uint32, TArray<uint8>> SynchronousResponseCache;
	FCriticalSection SynchronousResponseCacheCriticalSection;
	
	// Вспомогательные методы для работы с кэшем
	bool GetCachedResponse(uint32 MessageId, TArray<uint8>& OutData);
	void CacheResponse(uint32 MessageId, const TArray<uint8>& Data);
	void ClearCachedResponse(uint32 MessageId);
	
	// Буфер для приема данных
	static const uint32 BufferSize = 64 * 1024; // 64KB
};

