// Copyright 2025 Riz. All Rights Reserved.

#include "RizCEFIPCClient.h"
#include "HAL/PlatformProcess.h"
#include "Misc/DateTime.h"
#include "Math/UnrealMathUtility.h"
#include "RizCEFWebBrowserCore.h"
#include "Windows/WindowsHWrapper.h"

FRizCEFIPCClient::FRizCEFIPCClient()
	: Thread(nullptr)
	, bRunning(false)
	, bStopRequested(false)
	, PipeHandle(INVALID_HANDLE_VALUE)
	, NextMessageId(1)
{
}

FRizCEFIPCClient::~FRizCEFIPCClient()
{
	// В деструкторе Disconnect() уже вызывает Stop(), поэтому не дублируем вызов
	Disconnect();
}

uint32 FRizCEFIPCClient::Run()
{
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 4: IPC Client background thread started"));
	
	while (bRunning && !bStopRequested)
	{
		// Проверяем флаг остановки ПЕРЕД блокировкой в ReceiveMessage
		if (bStopRequested)
		{
			break;
		}
		
		if (PipeHandle == INVALID_HANDLE_VALUE)
		{
			FPlatformProcess::Sleep(0.1f);
			continue;
		}
		
		// Читаем сообщения (неблокирующе)
		TArray<uint8> ReceivedData;
		if (ReceiveMessage(ReceivedData))
		{
			// КРИТИЧЕСКОЕ ЛОГИРОВАНИЕ: Показываем размер полученных данных
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Run: Received message - ReceivedData.Num()=%d"), ReceivedData.Num());
			
			if (ReceivedData.Num() >= sizeof(FRizCEFIPCMessageHeader))
			{
				const FRizCEFIPCMessageHeader* Header = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ReceivedData.GetData());
				ERizCEFIPCMessageType MessageType = static_cast<ERizCEFIPCMessageType>(Header->MessageType);
				
				// КРИТИЧЕСКОЕ ЛОГИРОВАНИЕ: Показываем тип сообщения и размер
				UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Run: Processing message - MessageType=%d (raw=%u), ReceivedData.Num()=%d, Header->DataSize=%u, EVENT_FRAME_READY enum value=%d"), 
					static_cast<int32>(MessageType), Header->MessageType, ReceivedData.Num(), Header->DataSize, static_cast<int32>(ERizCEFIPCMessageType::EVENT_FRAME_READY));
				
				// Обрабатываем события и ответы с текстурами
				// ВАЖНО: Сравниваем как по enum, так и по числовому значению для диагностики
				if (MessageType == ERizCEFIPCMessageType::EVENT_FRAME_READY || Header->MessageType == 10)
				{
					// Вызываем callback для события готовности кадра
					UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Received EVENT_FRAME_READY for browser %d (new frame available). Calling OnFrameReady callback."), Header->BrowserId);
					if (OnFrameReady.IsBound())
					{
						UE_LOG(LogRizCEFWebBrowser, Log, TEXT("OnFrameReady callback is bound, executing..."));
						OnFrameReady.ExecuteIfBound(Header->BrowserId);
					}
					else
					{
						UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("OnFrameReady callback is NOT bound! Cannot process frame."));
					}
				}
				// УПРОЩЕННЫЙ ПРОТОКОЛ: Обрабатываем ответы с текстурами
				// Теперь передается только HANDLE (8 байт) без дополнительных данных
				else if (MessageType == ERizCEFIPCMessageType::RESPONSE_TEXTURE_HANDLE)
				{
					// Минимальный размер: header (24) + handle (8) = 32 байт
					const uint32 MinResponseSize = sizeof(FRizCEFIPCMessageHeader) + sizeof(void*); // header + HANDLE
					
					// КРИТИЧЕСКОЕ ЛОГИРОВАНИЕ: Показываем размеры для диагностики
					UE_LOG(LogRizCEFWebBrowser, Log, TEXT("RESPONSE_TEXTURE_HANDLE: ReceivedData.Num()=%d, MinResponseSize=%u"), 
						ReceivedData.Num(), MinResponseSize);
					
					if (ReceivedData.Num() >= MinResponseSize)
					{
						const FRizCEFIPCMessageHeader* ResponseHeader = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ReceivedData.GetData());
						const uint8_t* DataPtr = ReceivedData.GetData() + sizeof(FRizCEFIPCMessageHeader);
						
						FRizCEFTextureHandleResponse TextureResponse;
						FMemory::Memzero(&TextureResponse, sizeof(TextureResponse));
						TextureResponse.Header = *ResponseHeader;
						
						// Парсим только HANDLE (8 байт) - упрощенный протокол
						// HANDLE - это void*, читаем его через промежуточную переменную
						void* HandleValue;
						FMemory::Memcpy(&HandleValue, DataPtr, sizeof(void*));  // offset 0, 8 bytes
						TextureResponse.TextureHandle = HandleValue;
						
						// Остальные поля устанавливаем по умолчанию (так как они не передаются)
						TextureResponse.FrameId = 0;
						TextureResponse.Format = 87; // DXGI_FORMAT_B8G8R8A8_UNORM по умолчанию
						TextureResponse.bHasAlpha = true; // По умолчанию
						// Width и Height НЕ читаем - они хранятся локально в UE
						
						// Сохраняем ответ в хранилище
						{
							FScopeLock Lock(&TextureResponseCriticalSection);
							LastTextureResponses.Add(TextureResponse.Header.BrowserId, TextureResponse);
						}
						
						UE_LOG(LogRizCEFWebBrowser, Log, TEXT("RESPONSE_TEXTURE_HANDLE: Successfully processed handle 0x%p for browserId=%d (ReceivedData.Num()=%d)"), 
							HandleValue, TextureResponse.Header.BrowserId, ReceivedData.Num());
						
						// НЕ вызываем OnFrameReady здесь - это вызовет повторный запрос текстуры
						// Текстура будет обработана при следующем вызове HandleFrameReady из EVENT_FRAME_READY
					}
					else
					{
						UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("RESPONSE_TEXTURE_HANDLE: Invalid data size %d (expected at least %d)"), 
							ReceivedData.Num(), MinResponseSize);
					}
				}
				// ВАЖНО: Сохраняем RESPONSE_OK и RESPONSE_ERROR в кэш для синхронных операций
				// Фоновый поток может прочитать их раньше, чем синхронный код в SendInit/SendCreateBrowser
				else if (MessageType == ERizCEFIPCMessageType::RESPONSE_OK || MessageType == ERizCEFIPCMessageType::RESPONSE_ERROR)
				{
					// Сохраняем ответ в кэш по MessageId для синхронных операций
					CacheResponse(Header->MessageId, ReceivedData);
					UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Background thread: Received %s (MessageId=%u), cached for sync operations"), 
						MessageType == ERizCEFIPCMessageType::RESPONSE_OK ? TEXT("RESPONSE_OK") : TEXT("RESPONSE_ERROR"),
						Header->MessageId);
				}
			}
		}
		else
		{
			// Нет данных - спим немного, чтобы не нагружать CPU
			FPlatformProcess::Sleep(0.01f);
		}
	}
	
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 4: IPC Client background thread stopped"));
	return 0;
}

void FRizCEFIPCClient::Stop()
{
	// Проверяем, нужно ли что-то делать
	// ВАЖНО: Проверяем PipeHandle БЕЗ блокировки (это безопасно для чтения INVALID_HANDLE_VALUE)
	bool bNeedsCleanup = (Thread != nullptr || PipeHandle != INVALID_HANDLE_VALUE);
	if (!bNeedsCleanup && !bRunning)
	{
		return; // Уже остановлено
	}
	
	bStopRequested = true;
	bRunning = false;
	
	// ВАЖНО: Закрываем pipe handle ПЕРЕД удалением потока, чтобы поток мог выйти из ReceiveMessage()
	// Это предотвращает deadlock, когда поток держит PipeCriticalSection
	{
		FScopeLock Lock(&PipeCriticalSection);
		if (PipeHandle != INVALID_HANDLE_VALUE)
		{
			CloseHandle(PipeHandle);
			PipeHandle = INVALID_HANDLE_VALUE;
			UE_LOG(LogRizCEFWebBrowser, Verbose, TEXT("Stop(): Pipe handle closed"));
		}
	}
	
	if (Thread)
	{
		UE_LOG(LogRizCEFWebBrowser, Verbose, TEXT("Stop(): Thread exists, waiting for termination..."));
		
		// КРИТИЧНО: Не удаляем поток явно - это может вызвать deadlock или краш
		// Вместо этого полагаемся на то, что:
		// 1. Pipe handle уже закрыт - поток выйдет из ReceiveMessage()
		// 2. bStopRequested установлен - поток выйдет из Run()
		// 3. При уничтожении объекта (деструктор) поток будет автоматически завершен системой
		
		// Даём потоку немного времени на завершение (но не блокируемся)
		FPlatformProcess::Sleep(0.05f);
		
		// Обнуляем указатель - поток будет очищен системой
		// Это безопасно, так как при выходе из процесса все потоки завершаются автоматически
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("IPC client thread handle released (thread will terminate automatically)"));
		Thread = nullptr;
	}
	
	// Очищаем кэш ответов текстур для предотвращения утечек
	// ВАЖНО: При вызове из деструктора объект может разрушаться,
	// поэтому очищаем БЕЗ блокировки (TMap::Empty() безопасен для вызова без блокировки в этом контексте)
	// Критическая секция может быть уже разрушена, поэтому не используем её
	LastTextureResponses.Empty();
	SynchronousResponseCache.Empty();
}

void FRizCEFIPCClient::Exit()
{
	Stop();
}

bool FRizCEFIPCClient::Connect(const FString& PipeName)
{
	// ВАЖНО: Останавливаем предыдущее подключение перед созданием нового
	// Это предотвращает создание множественных потоков при повторных вызовах Connect()
	if (PipeHandle != INVALID_HANDLE_VALUE || Thread != nullptr)
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Connect() called while already connected. Disconnecting first..."));
		
		// Отменяем все callback'и ПЕРЕД остановкой
		OnFrameReady.Unbind();
		
		// Останавливаем поток и закрываем соединение
		Stop();
		
		// Даём время на остановку предыдущего подключения и завершение потока
		FPlatformProcess::Sleep(0.3f); // Увеличено до 300мс для более надежного завершения
		
		// Дополнительная проверка - убеждаемся, что Thread обнулен
		if (Thread != nullptr)
		{
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Connect() - Thread still exists after Stop(), forcing cleanup"));
			Thread = nullptr;
		}
		
		// Дополнительная проверка - убеждаемся, что handle закрыт
		if (PipeHandle != INVALID_HANDLE_VALUE)
		{
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Connect() - PipeHandle still open after Stop(), forcing close"));
			CloseHandle(PipeHandle);
			PipeHandle = INVALID_HANDLE_VALUE;
		}
	}
	
	// Пытаемся подключиться к Named Pipe с повторными попытками
	const int32 MaxRetries = 10;
	const float RetryDelay = 0.1f; // 100 мс между попытками
	
	{
		FScopeLock Lock(&PipeCriticalSection);
		
		// Проверяем ещё раз после остановки (на случай если Stop() уже закрыл handle)
		if (PipeHandle != INVALID_HANDLE_VALUE)
		{
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Already connected to IPC pipe"));
			return true;
		}
		
		CurrentPipeName = PipeName;
		
		for (int32 Retry = 0; Retry < MaxRetries; ++Retry)
		{
			// Пытаемся подключиться к Named Pipe
			PipeHandle = CreateFile(
				*CurrentPipeName,
				GENERIC_READ | GENERIC_WRITE,
				0,
				nullptr,
				OPEN_EXISTING,
				0,
				nullptr
			);
			
			if (PipeHandle != INVALID_HANDLE_VALUE)
			{
				UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Connected to IPC pipe: %s (attempt %d/%d)"), *PipeName, Retry + 1, MaxRetries);
				break; // Выходим из цикла retry
			}
			
			DWORD LastError = GetLastError();
			
			// ERROR_PIPE_BUSY означает, что pipe занят, но существует - ждём и повторяем
			if (LastError == ERROR_PIPE_BUSY)
			{
				if (Retry < MaxRetries - 1)
				{
					UE_LOG(LogRizCEFWebBrowser, Verbose, TEXT("Pipe busy, retrying connection to %s (attempt %d/%d)..."), *PipeName, Retry + 1, MaxRetries);
					FPlatformProcess::Sleep(RetryDelay);
					continue;
				}
			}
			// ERROR_FILE_NOT_FOUND означает, что pipe не существует (сервис не запущен)
			else if (LastError == ERROR_FILE_NOT_FOUND)
			{
				UE_LOG(LogRizCEFWebBrowser, Error, TEXT("Failed to connect to IPC pipe %s: Pipe not found (Error %d)"), *PipeName, LastError);
				UE_LOG(LogRizCEFWebBrowser, Error, TEXT("  -> CEF Render Service is not running. Please start RenderService.exe from:"));
				UE_LOG(LogRizCEFWebBrowser, Error, TEXT("     Temp\\CEF_RenderService\\bin\\x64\\Release\\RenderService.exe"));
				return false;
			}
			else
			{
				UE_LOG(LogRizCEFWebBrowser, Error, TEXT("Failed to connect to IPC pipe %s: Error %d"), *PipeName, LastError);
				if (Retry < MaxRetries - 1)
				{
					FPlatformProcess::Sleep(RetryDelay);
					continue;
				}
			}
		}
		
		// Если подключение успешно, запускаем фоновый поток
		if (PipeHandle != INVALID_HANDLE_VALUE)
		{
			// ШАГ 4: Запускаем фоновый поток для асинхронного чтения событий
			// КРИТИЧНО: Проверяем, что поток действительно не запущен
			if (Thread != nullptr)
			{
				UE_LOG(LogRizCEFWebBrowser, Error, TEXT("Connect() - Thread already exists! This should not happen. Forcing cleanup."));
				Thread = nullptr;
			}
			
			// Убеждаемся, что флаги сброшены перед созданием нового потока
			bRunning = false;
			bStopRequested = false;
			
			// Создаём новый поток
			bRunning = true;
			Thread = FRunnableThread::Create(this, TEXT("RizCEFIPCClient"));
			
			if (Thread)
			{
				UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 4: Started IPC client background thread (with synchronization)"));
			}
			else
			{
				UE_LOG(LogRizCEFWebBrowser, Error, TEXT("STEP 4: Failed to create IPC client background thread!"));
				bRunning = false;
				CloseHandle(PipeHandle);
				PipeHandle = INVALID_HANDLE_VALUE;
				return false;
			}
			
			return true;
		}
	}
	
	// Все попытки неудачны
	UE_LOG(LogRizCEFWebBrowser, Error, TEXT("Failed to connect to IPC pipe %s after %d attempts"), *PipeName, MaxRetries);
	UE_LOG(LogRizCEFWebBrowser, Error, TEXT("  -> Make sure CEF Render Service is running:"));
	UE_LOG(LogRizCEFWebBrowser, Error, TEXT("     Temp\\CEF_RenderService\\bin\\x64\\Release\\RenderService.exe"));
	
	return false;
}

void FRizCEFIPCClient::Disconnect()
{
	// Stop() уже закрывает pipe handle, так что просто вызываем его
	Stop();
	
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("Disconnected from IPC pipe: %s"), *CurrentPipeName);
}

uint32 FRizCEFIPCClient::GenerateMessageId()
{
	FScopeLock Lock(&MessageIdCriticalSection);
	return NextMessageId++;
}

bool FRizCEFIPCClient::SendMessage(const void* Data, uint32 Size)
{
	FScopeLock Lock(&PipeCriticalSection);
	
	if (PipeHandle == INVALID_HANDLE_VALUE)
	{
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("Cannot send message: not connected"));
		return false;
	}
	
	// Логируем тип сообщения для диагностики
	if (Size >= sizeof(FRizCEFIPCMessageHeader))
	{
		const FRizCEFIPCMessageHeader* Header = reinterpret_cast<const FRizCEFIPCMessageHeader*>(Data);
		ERizCEFIPCMessageType MessageType = static_cast<ERizCEFIPCMessageType>(Header->MessageType);
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("SendMessage: Sending message type=%d (MessageId=%u, BrowserId=%d, Size=%u)"), 
			static_cast<int32>(MessageType), Header->MessageId, Header->BrowserId, Size);
	}
	
	DWORD BytesWritten = 0;
	BOOL Result = WriteFile(
		PipeHandle,
		Data,
		Size,
		&BytesWritten,
		nullptr
	);
	
	if (!Result || BytesWritten != Size)
	{
		DWORD Error = GetLastError();
		UE_LOG(LogRizCEFWebBrowser, Error, TEXT("Failed to send IPC message: Error %d, BytesWritten=%u, Expected=%u"), Error, BytesWritten, Size);
		return false;
	}
	
	UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("SendMessage: Successfully sent %u bytes"), BytesWritten);
	return true;
}

bool FRizCEFIPCClient::ReceiveMessage(TArray<uint8>& OutData)
{
	// Проверяем флаг остановки ПЕРЕД блокировкой, чтобы избежать deadlock при shutdown
	if (bStopRequested)
	{
		return false;
	}
	
	// ВАЖНО: Блокируем доступ к pipe, чтобы избежать конфликтов между синхронным чтением и фоновым потоком
	FScopeLock Lock(&PipeCriticalSection);
	
	// Проверяем ещё раз после блокировки (на случай, если handle закрыли пока мы ждали блокировку)
	if (bStopRequested || PipeHandle == INVALID_HANDLE_VALUE)
	{
		return false;
	}
	
	// Проверяем, есть ли данные для чтения, чтобы не блокироваться
	DWORD BytesAvailable = 0;
	if (!PeekNamedPipe(PipeHandle, nullptr, 0, nullptr, &BytesAvailable, nullptr))
	{
		DWORD Error = GetLastError();
		if (Error == ERROR_BROKEN_PIPE || Error == ERROR_PIPE_NOT_CONNECTED)
		{
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Pipe broken/disconnected in ReceiveMessage"));
			return false;
		}
		// Если данных нет, возвращаем false
		return false;
	}
	
	// Если данных недостаточно для заголовка, возвращаем false
	if (BytesAvailable < sizeof(FRizCEFIPCMessageHeader))
	{
		return false;
	}
	
	// Читаем заголовок
	FRizCEFIPCMessageHeader Header;
	DWORD BytesRead = 0;
	
	BOOL Result = ReadFile(
		PipeHandle,
		&Header,
		sizeof(Header),
		&BytesRead,
		nullptr
	);
	
	if (!Result || BytesRead != sizeof(Header))
	{
		DWORD Error = GetLastError();
		if (Error == ERROR_BROKEN_PIPE || Error == ERROR_PIPE_NOT_CONNECTED || Error == ERROR_INVALID_HANDLE)
		{
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Pipe broken/disconnected/invalid while reading header"));
			return false;
		}
		return false;
	}
	
	// КРИТИЧЕСКОЕ ИСПРАВЛЕНИЕ: После чтения заголовка вызываем PeekNamedPipe СНОВА,
	// чтобы получить актуальное количество оставшихся байт
	// (старое значение BytesAvailable было получено ДО чтения заголовка)
	DWORD RemainingBytesAvailable = 0;
	if (!PeekNamedPipe(PipeHandle, nullptr, 0, nullptr, &RemainingBytesAvailable, nullptr))
	{
		DWORD Error = GetLastError();
		if (Error == ERROR_BROKEN_PIPE || Error == ERROR_PIPE_NOT_CONNECTED)
		{
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("Pipe broken/disconnected after reading header"));
			return false;
		}
		// Если PeekNamedPipe не сработал, используем вычисленное значение
		const uint32 HeaderSize = sizeof(FRizCEFIPCMessageHeader);
		RemainingBytesAvailable = (BytesAvailable >= HeaderSize) ? (BytesAvailable - HeaderSize) : 0;
	}
	
	// КРИТИЧЕСКАЯ ПРОВЕРКА: Валидация Header.DataSize после чтения
	if (Header.DataSize > 1000) // Максимум 1000 байт (handle = 8, response = 513)
	{
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("ReceiveMessage: CORRUPTED Header.DataSize=%u (max 1000 allowed)! Ignoring message."), 
			Header.DataSize);
		return false;
	}
	
	// Проверяем, что данные для тела сообщения доступны
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ReceiveMessage: Header read - messageType=%u, browserId=%u, dataSize=%u, bytesAvailable=%u, remainingBytes=%u"), 
		Header.MessageType, Header.BrowserId, Header.DataSize, BytesAvailable, RemainingBytesAvailable);
	
	if (RemainingBytesAvailable < Header.DataSize)
	{
		// Данных недостаточно, возвращаем false (не блокируемся)
		UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("ReceiveMessage: Not enough data available: need %u bytes of data, have %u remaining bytes (will retry)"), 
			Header.DataSize, RemainingBytesAvailable);
		return false;
	}
	
	// Читаем данные
	OutData.SetNum(sizeof(Header) + Header.DataSize);
	FMemory::Memcpy(OutData.GetData(), &Header, sizeof(Header));
	
	// КРИТИЧЕСКОЕ ЛОГИРОВАНИЕ: Показываем сколько данных ожидается
	UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ReceiveMessage: Preparing to read - messageType=%u, expectedDataSize=%u, remainingBytes=%u, totalSize=%u"), 
		Header.MessageType, Header.DataSize, RemainingBytesAvailable, OutData.Num());
	
	if (Header.DataSize > 0)
	{
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ReceiveMessage: Reading %u bytes of data (messageType=%u, remainingBytes=%u)"), 
			Header.DataSize, Header.MessageType, RemainingBytesAvailable);
		
		Result = ReadFile(
			PipeHandle,
			OutData.GetData() + sizeof(Header),
			Header.DataSize,
			&BytesRead,
			nullptr
		);
		
		// КРИТИЧЕСКОЕ ЛОГИРОВАНИЕ: Показываем сколько байт было прочитано
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ReceiveMessage: ReadFile result - expected=%u bytes, actuallyRead=%u bytes, success=%d"), 
			Header.DataSize, BytesRead, Result ? 1 : 0);
		
		if (!Result || BytesRead != Header.DataSize)
		{
			DWORD Error = GetLastError();
			if (Error == ERROR_BROKEN_PIPE || Error == ERROR_PIPE_NOT_CONNECTED || Error == ERROR_INVALID_HANDLE)
			{
				UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("ReceiveMessage: Pipe broken/disconnected/invalid while reading body (dataSize=%u, bytesRead=%u)"), 
					Header.DataSize, BytesRead);
				return false;
			}
			UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("ReceiveMessage: Failed to read message body: expected %u, got %u (messageType=%u)"), 
				Header.DataSize, BytesRead, Header.MessageType);
			return false;
		}
		
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("ReceiveMessage: Successfully read %u bytes of data (messageType=%u, expected=%u, totalSize=%d)"), 
			BytesRead, Header.MessageType, Header.DataSize, OutData.Num());
	}
	else
	{
		UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("ReceiveMessage: No data to read (dataSize=0, messageType=%u)"), Header.MessageType);
	}
	
	return true;
}

bool FRizCEFIPCClient::SendInit()
{
	FRizCEFIPCMessageHeader Header;
	FMemory::Memzero(&Header, sizeof(Header));
	Header.MessageId = GenerateMessageId();
	Header.MessageType = static_cast<uint32>(ERizCEFIPCMessageType::CMD_INIT);
	Header.BrowserId = 0;
	Header.DataSize = 0;
	Header.Timestamp = FDateTime::Now().ToUnixTimestamp() * 1000; // Milliseconds
	
	if (!SendMessage(&Header, sizeof(Header)))
	{
		return false;
	}
	
	// ШАГ 3: Ждем ответа RESPONSE_OK (с таймаутом, чтобы не блокировать)
	// Сначала проверяем кэш (фоновый поток мог прочитать ответ раньше)
	TArray<uint8> ResponseData;
	if (GetCachedResponse(Header.MessageId, ResponseData))
	{
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("SendInit: Found cached response for MessageId=%u"), Header.MessageId);
		// Очищаем кэш после использования
		ClearCachedResponse(Header.MessageId);
		
		if (ResponseData.Num() >= sizeof(FRizCEFIPCMessageHeader))
		{
			const FRizCEFIPCMessageHeader* ResponseHeader = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ResponseData.GetData());
			ERizCEFIPCMessageType ResponseType = static_cast<ERizCEFIPCMessageType>(ResponseHeader->MessageType);

			if (ResponseType == ERizCEFIPCMessageType::RESPONSE_OK)
			{
				UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 3: Received RESPONSE_OK for CMD_INIT (from cache)"));
				return true;
			}
			else if (ResponseType == ERizCEFIPCMessageType::RESPONSE_ERROR)
			{
				if (ResponseData.Num() >= sizeof(FRizCEFResponseMessage))
				{
					const FRizCEFResponseMessage* ErrorResponse = reinterpret_cast<const FRizCEFResponseMessage*>(ResponseData.GetData());
					UE_LOG(LogRizCEFWebBrowser, Error, TEXT("STEP 3: Received RESPONSE_ERROR for CMD_INIT: %s"), ErrorResponse->ErrorMessage);
				}
				return false;
			}
		}
	}
	
	// Если ответа нет в кэше, пытаемся прочитать из pipe
	const float MaxWaitTime = 1.0f; // Максимум 1 секунда ожидания
	const float WaitStep = 0.01f; // Проверяем каждые 10мс
	float ElapsedTime = 0.0f;
	
	while (ElapsedTime < MaxWaitTime)
	{
		// Сначала проверяем кэш (на случай, если фоновый поток прочитал ответ в это время)
		if (GetCachedResponse(Header.MessageId, ResponseData))
		{
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("SendInit: Found cached response for MessageId=%u (during wait)"), Header.MessageId);
			ClearCachedResponse(Header.MessageId);
			
			if (ResponseData.Num() >= sizeof(FRizCEFIPCMessageHeader))
			{
				const FRizCEFIPCMessageHeader* ResponseHeader = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ResponseData.GetData());
				ERizCEFIPCMessageType ResponseType = static_cast<ERizCEFIPCMessageType>(ResponseHeader->MessageType);

				if (ResponseType == ERizCEFIPCMessageType::RESPONSE_OK)
				{
					UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 3: Received RESPONSE_OK for CMD_INIT (from cache during wait)"));
					return true;
				}
				else if (ResponseType == ERizCEFIPCMessageType::RESPONSE_ERROR)
				{
					if (ResponseData.Num() >= sizeof(FRizCEFResponseMessage))
					{
						const FRizCEFResponseMessage* ErrorResponse = reinterpret_cast<const FRizCEFResponseMessage*>(ResponseData.GetData());
						UE_LOG(LogRizCEFWebBrowser, Error, TEXT("STEP 3: Received RESPONSE_ERROR for CMD_INIT: %s"), ErrorResponse->ErrorMessage);
					}
					return false;
				}
			}
		}
		
		// Пытаемся прочитать ответ из pipe
		if (ReceiveMessage(ResponseData))
		{
			if (ResponseData.Num() >= sizeof(FRizCEFIPCMessageHeader))
			{
				const FRizCEFIPCMessageHeader* ResponseHeader = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ResponseData.GetData());
				UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("SendInit: Received message (MessageId=%u, Type=%d, ExpectedId=%u)"), 
					ResponseHeader->MessageId, ResponseHeader->MessageType, Header.MessageId);

				// Проверяем, что это ответ на наш запрос (по MessageId)
				if (ResponseHeader->MessageId == Header.MessageId)
				{
					ERizCEFIPCMessageType ResponseType = static_cast<ERizCEFIPCMessageType>(ResponseHeader->MessageType);

					if (ResponseType == ERizCEFIPCMessageType::RESPONSE_OK)
					{
						UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 3: Received RESPONSE_OK for CMD_INIT"));
						return true;
					}
					else if (ResponseType == ERizCEFIPCMessageType::RESPONSE_ERROR)
					{
						if (ResponseData.Num() >= sizeof(FRizCEFResponseMessage))
						{
							const FRizCEFResponseMessage* ErrorResponse = reinterpret_cast<const FRizCEFResponseMessage*>(ResponseData.GetData());
							UE_LOG(LogRizCEFWebBrowser, Error, TEXT("STEP 3: Received RESPONSE_ERROR for CMD_INIT: %s"), ErrorResponse->ErrorMessage);
						}
						return false;
					}
				}
			}
		}

		FPlatformProcess::Sleep(WaitStep);
		ElapsedTime += WaitStep;
	}

	UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("STEP 3: Timeout waiting for RESPONSE_OK for CMD_INIT"));
	return false; // Таймаут - ответ не получен
}

bool FRizCEFIPCClient::SendCreateBrowser(int32 BrowserId, int32 Width, int32 Height, const FString& InitialUrl)
{
	FRizCEFCreateBrowserMessage Message;
	FMemory::Memzero(&Message, sizeof(Message));
	Message.Header.MessageId = GenerateMessageId();
	Message.Header.MessageType = static_cast<uint32>(ERizCEFIPCMessageType::CMD_CREATE_BROWSER);
	Message.Header.BrowserId = BrowserId;
	Message.Header.DataSize = sizeof(Message) - sizeof(FRizCEFIPCMessageHeader);
	Message.Header.Timestamp = FDateTime::Now().ToUnixTimestamp() * 1000;
	
	Message.Width = Width;
	Message.Height = Height;
	
	// Копируем URL (конвертируем из TCHAR в wchar_t для совместимости с CEF_RenderService)
	// На Windows TCHAR это wchar_t, но используем явное преобразование для ясности
	const TCHAR* UrlPtr = *InitialUrl;
	int32 UrlLen = FMath::Min(InitialUrl.Len(), 511); // Оставляем место для нуля
	FMemory::Memcpy(Message.InitialUrl, UrlPtr, UrlLen * sizeof(wchar_t));
	Message.InitialUrl[UrlLen] = L'\0';
	
	if (!SendMessage(&Message, sizeof(Message)))
	{
		return false;
	}
	
	// ШАГ 3: Ждем ответа RESPONSE_OK (с таймаутом, чтобы не блокировать)
	// Сначала проверяем кэш (фоновый поток мог прочитать ответ раньше)
	TArray<uint8> ResponseData;
	if (GetCachedResponse(Message.Header.MessageId, ResponseData))
	{
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("SendCreateBrowser: Found cached response for MessageId=%u"), Message.Header.MessageId);
		// Очищаем кэш после использования
		ClearCachedResponse(Message.Header.MessageId);
		
		if (ResponseData.Num() >= sizeof(FRizCEFIPCMessageHeader))
		{
			const FRizCEFIPCMessageHeader* ResponseHeader = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ResponseData.GetData());
			ERizCEFIPCMessageType ResponseType = static_cast<ERizCEFIPCMessageType>(ResponseHeader->MessageType);

			if (ResponseType == ERizCEFIPCMessageType::RESPONSE_OK)
			{
				UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 3: Received RESPONSE_OK for CMD_CREATE_BROWSER (browser %d, from cache)"), BrowserId);
				return true;
			}
			else if (ResponseType == ERizCEFIPCMessageType::RESPONSE_ERROR)
			{
				if (ResponseData.Num() >= sizeof(FRizCEFResponseMessage))
				{
					const FRizCEFResponseMessage* ErrorResponse = reinterpret_cast<const FRizCEFResponseMessage*>(ResponseData.GetData());
					UE_LOG(LogRizCEFWebBrowser, Error, TEXT("STEP 3: Received RESPONSE_ERROR for CMD_CREATE_BROWSER: %s"), ErrorResponse->ErrorMessage);
				}
				return false;
			}
		}
	}
	
	// Если ответа нет в кэше, пытаемся прочитать из pipe
	const float MaxWaitTime = 1.0f; // Максимум 1 секунда ожидания
	const float WaitStep = 0.01f; // Проверяем каждые 10мс
	float ElapsedTime = 0.0f;
	
	while (ElapsedTime < MaxWaitTime)
	{
		// Сначала проверяем кэш (на случай, если фоновый поток прочитал ответ в это время)
		if (GetCachedResponse(Message.Header.MessageId, ResponseData))
		{
			UE_LOG(LogRizCEFWebBrowser, Log, TEXT("SendCreateBrowser: Found cached response for MessageId=%u (during wait)"), Message.Header.MessageId);
			ClearCachedResponse(Message.Header.MessageId);
			
			if (ResponseData.Num() >= sizeof(FRizCEFIPCMessageHeader))
			{
				const FRizCEFIPCMessageHeader* ResponseHeader = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ResponseData.GetData());
				ERizCEFIPCMessageType ResponseType = static_cast<ERizCEFIPCMessageType>(ResponseHeader->MessageType);

				if (ResponseType == ERizCEFIPCMessageType::RESPONSE_OK)
				{
					UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 3: Received RESPONSE_OK for CMD_CREATE_BROWSER (browser %d, from cache during wait)"), BrowserId);
					return true;
				}
				else if (ResponseType == ERizCEFIPCMessageType::RESPONSE_ERROR)
				{
					if (ResponseData.Num() >= sizeof(FRizCEFResponseMessage))
					{
						const FRizCEFResponseMessage* ErrorResponse = reinterpret_cast<const FRizCEFResponseMessage*>(ResponseData.GetData());
						UE_LOG(LogRizCEFWebBrowser, Error, TEXT("STEP 3: Received RESPONSE_ERROR for CMD_CREATE_BROWSER: %s"), ErrorResponse->ErrorMessage);
					}
					return false;
				}
			}
		}
		
		// Пытаемся прочитать ответ из pipe
		if (ReceiveMessage(ResponseData))
		{
			if (ResponseData.Num() >= sizeof(FRizCEFIPCMessageHeader))
			{
				const FRizCEFIPCMessageHeader* ResponseHeader = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ResponseData.GetData());
				UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("SendCreateBrowser: Received message (MessageId=%u, Type=%d, ExpectedId=%u)"), 
					ResponseHeader->MessageId, ResponseHeader->MessageType, Message.Header.MessageId);

				// Проверяем, что это ответ на наш запрос (по MessageId)
				if (ResponseHeader->MessageId == Message.Header.MessageId)
				{
					ERizCEFIPCMessageType ResponseType = static_cast<ERizCEFIPCMessageType>(ResponseHeader->MessageType);

					if (ResponseType == ERizCEFIPCMessageType::RESPONSE_OK)
					{
						UE_LOG(LogRizCEFWebBrowser, Log, TEXT("STEP 3: Received RESPONSE_OK for CMD_CREATE_BROWSER (browser %d)"), BrowserId);
						return true;
					}
					else if (ResponseType == ERizCEFIPCMessageType::RESPONSE_ERROR)
					{
						if (ResponseData.Num() >= sizeof(FRizCEFResponseMessage))
						{
							const FRizCEFResponseMessage* ErrorResponse = reinterpret_cast<const FRizCEFResponseMessage*>(ResponseData.GetData());
							UE_LOG(LogRizCEFWebBrowser, Error, TEXT("STEP 3: Received RESPONSE_ERROR for CMD_CREATE_BROWSER: %s"), ErrorResponse->ErrorMessage);
						}
						return false;
					}
				}
			}
		}

		FPlatformProcess::Sleep(WaitStep);
		ElapsedTime += WaitStep;
	}
	
	UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("STEP 3: Timeout waiting for RESPONSE_OK for CMD_CREATE_BROWSER (browser %d)"), BrowserId);
	return false; // Таймаут - ответ не получен
}

bool FRizCEFIPCClient::SendLoadURL(int32 BrowserId, const FString& URL)
{
	FRizCEFLoadUrlMessage Message;
	FMemory::Memzero(&Message, sizeof(Message));
	Message.Header.MessageId = GenerateMessageId();
	Message.Header.MessageType = static_cast<uint32>(ERizCEFIPCMessageType::CMD_LOAD_URL);
	Message.Header.BrowserId = BrowserId;
	Message.Header.DataSize = sizeof(Message) - sizeof(FRizCEFIPCMessageHeader);
	Message.Header.Timestamp = FDateTime::Now().ToUnixTimestamp() * 1000;
	
	// Копируем URL (конвертируем из TCHAR в wchar_t для совместимости с CEF_RenderService)
	const TCHAR* UrlPtr = *URL;
	int32 UrlLen = FMath::Min(URL.Len(), 511);
	FMemory::Memcpy(Message.Url, UrlPtr, UrlLen * sizeof(wchar_t));
	Message.Url[UrlLen] = L'\0';
	
	Message.bIsFileUrl = URL.StartsWith(TEXT("file://"));
	
	return SendMessage(&Message, sizeof(Message));
}

bool FRizCEFIPCClient::SendGetFrameTexture(int32 BrowserId, FRizCEFTextureHandleResponse& Response)
{
	FRizCEFGetFrameTextureMessage Message;
	FMemory::Memzero(&Message, sizeof(Message));
	Message.Header.MessageId = GenerateMessageId();
	Message.Header.MessageType = static_cast<uint32>(ERizCEFIPCMessageType::CMD_GET_FRAME_TEXTURE);
	Message.Header.BrowserId = BrowserId;
	Message.Header.DataSize = sizeof(Message) - sizeof(FRizCEFIPCMessageHeader);
	Message.Header.Timestamp = FDateTime::Now().ToUnixTimestamp() * 1000;
	
	Message.bWaitForFrame = false; // НЕ ждем кадр синхронно - используем события
	Message.TimeoutMs = 0; // Таймаут не нужен, так как не ждем
	
	if (!SendMessage(&Message, sizeof(Message)))
	{
		return false;
	}
	
	// ВАЖНО: Не ждем ответ синхронно - это блокирует главный поток!
	// Ответ будет получен асинхронно через поток чтения IPC и HandleFrameReady
	
	// Пытаемся получить ответ, если он уже доступен (неблокирующе)
	// Но не блокируемся, если ответа нет
	const float MaxWaitTime = 0.1f; // Максимум 100мс ожидания
	const float WaitStep = 0.01f; // Проверяем каждые 10мс
	float ElapsedTime = 0.0f;
	
	TArray<uint8> ResponseData;
	while (ElapsedTime < MaxWaitTime)
	{
		if (ReceiveMessage(ResponseData))
		{
			// ВАЖНО: Размер данных без width/height: header (24) + handle (8) + frameId (8) + format (4) + hasAlpha (1) = 45 байт
			const uint32 MinResponseSize = sizeof(FRizCEFIPCMessageHeader) + 8 + 8 + 4 + 1; // header + handle + frameId + format + hasAlpha
			if (ResponseData.Num() >= MinResponseSize)
			{
				const FRizCEFIPCMessageHeader* ResponseHeader = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ResponseData.GetData());
				// Проверяем, что это ответ на наш запрос
				if (static_cast<ERizCEFIPCMessageType>(ResponseHeader->MessageType) == ERizCEFIPCMessageType::RESPONSE_TEXTURE_HANDLE &&
				    ResponseHeader->BrowserId == BrowserId)
				{
					// Парсим данные вручную (без width/height)
					const uint8_t* DataPtr = ResponseData.GetData() + sizeof(FRizCEFIPCMessageHeader);
					FMemory::Memzero(&Response, sizeof(Response));
					Response.Header = *ResponseHeader;
					// HANDLE - это void*, читаем его через промежуточную переменную
					void* HandleValue;
					FMemory::Memcpy(&HandleValue, DataPtr, sizeof(void*));  // offset 0, 8 bytes
					Response.TextureHandle = HandleValue;
					Response.FrameId = *reinterpret_cast<const uint64*>(DataPtr + 8);   // offset 8, 8 bytes
					Response.Format = *reinterpret_cast<const uint32*>(DataPtr + 16);   // offset 16, 4 bytes
					Response.bHasAlpha = *reinterpret_cast<const bool*>(DataPtr + 20);  // offset 20, 1 byte
					// Width и Height НЕ читаем - они будут 0, но мы используем локально сохраненные значения в ProcessTextureResponse
					return true;
				}
			}
		}
		
		FPlatformProcess::Sleep(WaitStep);
		ElapsedTime += WaitStep;
	}
	
	// Ответ не получен в течение таймаута - это нормально, он придет позже асинхронно
	UE_LOG(LogRizCEFWebBrowser, VeryVerbose, TEXT("Texture response not available yet for browser %d (will be received async)"), BrowserId);
	return false;
}

bool FRizCEFIPCClient::SendExecuteJavaScript(int32 BrowserId, const FString& JavaScript)
{
	FRizCEFExecuteJavaScriptMessage Message;
	FMemory::Memzero(&Message, sizeof(Message));
	Message.Header.MessageId = GenerateMessageId();
	Message.Header.MessageType = static_cast<uint32>(ERizCEFIPCMessageType::CMD_EXECUTE_JAVASCRIPT);
	Message.Header.BrowserId = BrowserId;
	Message.Header.DataSize = sizeof(Message) - sizeof(FRizCEFIPCMessageHeader);
	Message.Header.Timestamp = FDateTime::Now().ToUnixTimestamp() * 1000;
	
	// Копируем JavaScript код (конвертируем из TCHAR в wchar_t для совместимости с CEF_RenderService)
	const TCHAR* ScriptPtr = *JavaScript;
	int32 ScriptLen = FMath::Min(JavaScript.Len(), 4095); // Оставляем место для нуля
	FMemory::Memcpy(Message.Script, ScriptPtr, ScriptLen * sizeof(wchar_t));
	Message.Script[ScriptLen] = L'\0';
	
	if (!SendMessage(&Message, sizeof(Message)))
	{
		return false;
	}
	
	// Ждем ответа RESPONSE_OK (с таймаутом, чтобы не блокировать)
	// Сначала проверяем кэш (фоновый поток мог прочитать ответ раньше)
	TArray<uint8> ResponseData;
	if (GetCachedResponse(Message.Header.MessageId, ResponseData))
	{
		UE_LOG(LogRizCEFWebBrowser, Log, TEXT("SendExecuteJavaScript: Found cached response for MessageId=%u"), Message.Header.MessageId);
		ClearCachedResponse(Message.Header.MessageId);
		
		if (ResponseData.Num() >= sizeof(FRizCEFIPCMessageHeader))
		{
			const FRizCEFIPCMessageHeader* ResponseHeader = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ResponseData.GetData());
			ERizCEFIPCMessageType ResponseType = static_cast<ERizCEFIPCMessageType>(ResponseHeader->MessageType);
			
			if (ResponseType == ERizCEFIPCMessageType::RESPONSE_OK)
			{
				return true;
			}
			else if (ResponseType == ERizCEFIPCMessageType::RESPONSE_ERROR)
			{
				UE_LOG(LogRizCEFWebBrowser, Error, TEXT("SendExecuteJavaScript: Received RESPONSE_ERROR"));
				return false;
			}
		}
	}
	
	// Ждем ответа с таймаутом
	const float MaxWaitTime = 0.2f; // 200мс
	const float WaitStep = 0.01f; // Проверяем каждые 10мс
	float ElapsedTime = 0.0f;
	
	while (ElapsedTime < MaxWaitTime)
	{
		if (GetCachedResponse(Message.Header.MessageId, ResponseData))
		{
			ClearCachedResponse(Message.Header.MessageId);
			
			if (ResponseData.Num() >= sizeof(FRizCEFIPCMessageHeader))
			{
				const FRizCEFIPCMessageHeader* ResponseHeader = reinterpret_cast<const FRizCEFIPCMessageHeader*>(ResponseData.GetData());
				ERizCEFIPCMessageType ResponseType = static_cast<ERizCEFIPCMessageType>(ResponseHeader->MessageType);
				
				if (ResponseType == ERizCEFIPCMessageType::RESPONSE_OK)
				{
					UE_LOG(LogRizCEFWebBrowser, Log, TEXT("SendExecuteJavaScript: Received RESPONSE_OK (MessageId=%u)"), Message.Header.MessageId);
					return true;
				}
				else if (ResponseType == ERizCEFIPCMessageType::RESPONSE_ERROR)
				{
					UE_LOG(LogRizCEFWebBrowser, Error, TEXT("SendExecuteJavaScript: Received RESPONSE_ERROR (MessageId=%u)"), Message.Header.MessageId);
					return false;
				}
			}
		}
		
		FPlatformProcess::Sleep(WaitStep);
		ElapsedTime += WaitStep;
	}
	
	UE_LOG(LogRizCEFWebBrowser, Warning, TEXT("SendExecuteJavaScript: Timeout waiting for response (MessageId=%u)"), Message.Header.MessageId);
	return false; // Таймаут
}

bool FRizCEFIPCClient::SendShutdown()
{
	FRizCEFIPCMessageHeader Header;
	FMemory::Memzero(&Header, sizeof(Header));
	Header.MessageId = GenerateMessageId();
	Header.MessageType = static_cast<uint32>(ERizCEFIPCMessageType::CMD_SHUTDOWN);
	Header.BrowserId = 0;
	Header.DataSize = 0;
	Header.Timestamp = FDateTime::Now().ToUnixTimestamp() * 1000;
	
	return SendMessage(&Header, sizeof(Header));
}

bool FRizCEFIPCClient::GetLastTextureResponse(int32 BrowserId, FRizCEFTextureHandleResponse& OutResponse)
{
	FScopeLock Lock(&TextureResponseCriticalSection);
	
	if (const FRizCEFTextureHandleResponse* Response = LastTextureResponses.Find(BrowserId))
	{
		OutResponse = *Response;
		return true;
	}
	
	return false;
}

bool FRizCEFIPCClient::GetCachedResponse(uint32 MessageId, TArray<uint8>& OutData)
{
	FScopeLock Lock(&SynchronousResponseCacheCriticalSection);
	
	if (const TArray<uint8>* CachedData = SynchronousResponseCache.Find(MessageId))
	{
		OutData = *CachedData;
		return true;
	}
	
	return false;
}

void FRizCEFIPCClient::CacheResponse(uint32 MessageId, const TArray<uint8>& Data)
{
	FScopeLock Lock(&SynchronousResponseCacheCriticalSection);
	SynchronousResponseCache.Add(MessageId, Data);
}

void FRizCEFIPCClient::ClearCachedResponse(uint32 MessageId)
{
	FScopeLock Lock(&SynchronousResponseCacheCriticalSection);
	SynchronousResponseCache.Remove(MessageId);
}

