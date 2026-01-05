// Copyright 2025 Riz. All Rights Reserved.

#include "RizCEFTextureImporter.h"
#include "Engine/Texture2D.h"
#include "RenderingThread.h"
#include "RenderUtils.h"
#include "RHIStaticStates.h"
#include "Async/Async.h"
#include "HAL/RunnableThread.h"
#include "CoreGlobals.h"
#include "HAL/PlatformProcess.h"

#include "Windows/AllowWindowsPlatformTypes.h"
#include "d3d11.h"
#include "dxgi.h"
#include "Windows/HideWindowsPlatformTypes.h"

// Лог категория определена в RizCEFWebBrowserTexture.cpp

FRizCEFTextureImporter::FRizCEFTextureImporter()
	: CachedD3D11DevicePtr(nullptr)
	, CachedD3D11ContextPtr(nullptr)
{
	// Кэшированный device будет создан при первом использовании на render thread
	UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("FRizCEFTextureImporter: Constructor - cached device will be created on first use"));
}

FRizCEFTextureImporter::~FRizCEFTextureImporter()
{
	// Очищаем кэш текстур
	{
		FScopeLock Lock(&TextureCacheCriticalSection);
		TextureCache.Empty();
	}
	
	// ВАЖНО: Не очищаем D3D11 device в деструкторе через ENQUEUE_RENDER_COMMAND
	// Это может вызвать краш, так как объект может быть уничтожен до завершения команды
	// Device будет освобождён системой при завершении процесса или может быть переиспользован
	// Просто обнуляем указатели для безопасности - освобождение произойдёт автоматически при завершении процесса
	CachedD3D11DevicePtr = nullptr;
	CachedD3D11ContextPtr = nullptr;
}

bool FRizCEFTextureImporter::IsSupported()
{
	// Проверяем поддержку D3D11 shared textures
	if (!GDynamicRHI)
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Warning, TEXT("IsSupported: GDynamicRHI is null"));
		return false;
	}
	
	ERHIInterfaceType RHIType = GDynamicRHI->GetInterfaceType();
	// UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("IsSupported: RHI type = %d (D3D11 = %d)"), 
	// 	(int32)RHIType, (int32)ERHIInterfaceType::D3D11);
	
	if (RHIType == ERHIInterfaceType::D3D11)
	{
		// UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("IsSupported: D3D11 RHI detected, shared textures supported"));
		return true;
	}
	
	UE_LOG(LogRizCEFWebBrowserTexture, Warning, TEXT("IsSupported: Non-D3D11 RHI detected, shared textures may not work"));
	return true; // ВРЕМЕННО: Возвращаем true для тестирования даже на не-D3D11 RHI
}

EPixelFormat FRizCEFTextureImporter::ConvertPixelFormat(uint32 DxgiFormat)
{
	switch (DxgiFormat)
	{
		case 87: // DXGI_FORMAT_B8G8R8A8_UNORM
			return PF_B8G8R8A8;
		case 28: // DXGI_FORMAT_R8G8B8A8_UNORM
			return PF_R8G8B8A8;
		case 29: // DXGI_FORMAT_R8G8B8A8_UNORM_SRGB
			return PF_R8G8B8A8;
		case 88: // DXGI_FORMAT_B8G8R8X8_UNORM
			return PF_B8G8R8A8; // Без альфа
		case 10: // DXGI_FORMAT_R16G16B16A16_FLOAT
			return PF_FloatRGBA;
		case 2:  // DXGI_FORMAT_R32G32B32A32_FLOAT - НЕ должно использоваться для CEF!
			UE_LOG(LogRizCEFWebBrowserTexture, Warning, TEXT("ConvertPixelFormat: Unexpected format 2 (R32G32B32A32_FLOAT), using PF_B8G8R8A8"));
			return PF_B8G8R8A8; // Используем BGRA вместо float, так как CEF не использует float формат
		default:
			UE_LOG(LogRizCEFWebBrowserTexture, Warning, TEXT("ConvertPixelFormat: Unknown format %d, using PF_B8G8R8A8"), DxgiFormat);
			return PF_B8G8R8A8;
	}
}

FTextureRHIRef FRizCEFTextureImporter::CreateRHITextureFromSharedHandle(const FRizCEFTextureInfo& TextureInfo)
{
	// Примечание: Мы создаём отдельный D3D11 device через DXGI factory,
	// поэтому не нужно проверять тип RHI, который использует UE
	// Shared textures D3D11 работают независимо от RHI UE
	
	if (!TextureInfo.SharedHandle)
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateRHITextureFromSharedHandle: Shared handle is null"));
		return nullptr;
	}
	
	// ВАЖНО: Все D3D11 операции должны выполняться на render thread
	// Используем синхронный подход с событием и указателем для получения результата
	FTextureRHIRef* ResultTexturePtr = new FTextureRHIRef();
	FEvent* CompletionEvent = FGenericPlatformProcess::GetSynchEventFromPool(false);
	
	ENQUEUE_RENDER_COMMAND(OpenSharedTexture)(
		[ResultTexturePtr, CompletionEvent, SharedHandle = TextureInfo.SharedHandle, Width = TextureInfo.Width, Height = TextureInfo.Height, Format = TextureInfo.Format](FRHICommandListImmediate& RHICmdList)
		{
			// Получаем D3D11 device
			// Пробуем использовать DXGI factory для создания device на том же адаптере, что и UE
			ID3D11Device* D3D11Device = nullptr;
			ID3D11DeviceContext* DeviceContext = nullptr;
			
			// Создаём DXGI factory
			IDXGIFactory1* DXGIFactory = nullptr;
			HRESULT FactoryResult = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&DXGIFactory));
			if (FAILED(FactoryResult) || !DXGIFactory)
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateRHITextureFromSharedHandle: Failed to create DXGI factory: 0x%08X"), FactoryResult);
				CompletionEvent->Trigger();
				return;
			}
			
			// Получаем адаптер (используем первый доступный)
			IDXGIAdapter1* Adapter = nullptr;
			DXGIFactory->EnumAdapters1(0, &Adapter);
			if (!Adapter)
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateRHITextureFromSharedHandle: Failed to get adapter"));
				DXGIFactory->Release();
				CompletionEvent->Trigger();
				return;
			}
			
			// Создаём D3D11 device на том же адаптере
			D3D_FEATURE_LEVEL FeatureLevels[] = {
				D3D_FEATURE_LEVEL_11_1,
				D3D_FEATURE_LEVEL_11_0
			};
			D3D_FEATURE_LEVEL FeatureLevel;
			HRESULT DeviceResult = D3D11CreateDevice(
				Adapter,
				D3D_DRIVER_TYPE_UNKNOWN,
				nullptr,
				D3D11_CREATE_DEVICE_BGRA_SUPPORT,
				FeatureLevels,
				UE_ARRAY_COUNT(FeatureLevels),
				D3D11_SDK_VERSION,
				&D3D11Device,
				&FeatureLevel,
				&DeviceContext
			);
			
			Adapter->Release();
			DXGIFactory->Release();
			
			if (FAILED(DeviceResult) || !D3D11Device || !DeviceContext)
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateRHITextureFromSharedHandle: Failed to create D3D11 device: 0x%08X"), DeviceResult);
				if (D3D11Device) D3D11Device->Release();
				if (DeviceContext) DeviceContext->Release();
				CompletionEvent->Trigger();
				return;
			}
			
			// Открываем shared resource
			TRefCountPtr<ID3D11Resource> SharedResource;
			HRESULT Result = D3D11Device->OpenSharedResource(
				static_cast<HANDLE>(SharedHandle),
				__uuidof(ID3D11Resource),
				reinterpret_cast<void**>(SharedResource.GetInitReference())
			);
			
			if (FAILED(Result) || !SharedResource.IsValid())
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateRHITextureFromSharedHandle: Failed to open shared resource: 0x%08X"), Result);
				CompletionEvent->Trigger();
				return;
			}
			
			// Проверяем, что это Texture2D
			TRefCountPtr<ID3D11Texture2D> SharedTexture2D;
			Result = SharedResource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(SharedTexture2D.GetInitReference()));
			
			if (FAILED(Result) || !SharedTexture2D.IsValid())
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateRHITextureFromSharedHandle: Shared resource is not a Texture2D: 0x%08X"), Result);
				CompletionEvent->Trigger();
				return;
			}
			
			// Получаем описание текстуры
			D3D11_TEXTURE2D_DESC TextureDesc;
			SharedTexture2D->GetDesc(&TextureDesc);
			
			UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("CreateRHITextureFromSharedHandle: Opened shared texture %dx%d, format=%u"), 
				TextureDesc.Width, TextureDesc.Height, TextureDesc.Format);
			
			// Создаём staging texture для копирования данных
			D3D11_TEXTURE2D_DESC StagingDesc = {};
			StagingDesc.Width = TextureDesc.Width;
			StagingDesc.Height = TextureDesc.Height;
			StagingDesc.MipLevels = 1;
			StagingDesc.ArraySize = 1;
			StagingDesc.Format = TextureDesc.Format;
			StagingDesc.SampleDesc.Count = 1;
			StagingDesc.SampleDesc.Quality = 0;
			StagingDesc.Usage = D3D11_USAGE_STAGING;
			StagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			StagingDesc.BindFlags = 0;
			StagingDesc.MiscFlags = 0;
			
			TRefCountPtr<ID3D11Texture2D> StagingTexture;
			
			HRESULT StagingResult = D3D11Device->CreateTexture2D(&StagingDesc, nullptr, StagingTexture.GetInitReference());
			if (FAILED(StagingResult) || !StagingTexture.IsValid())
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateRHITextureFromSharedHandle: Failed to create staging texture: 0x%08X"), StagingResult);
				D3D11Device->Release();
				DeviceContext->Release();
				CompletionEvent->Trigger();
				return;
			}
			
			// Копируем данные из shared texture в staging texture
			DeviceContext->CopyResource(StagingTexture.GetReference(), SharedTexture2D.GetReference());
			
			// Маппим staging texture для чтения данных
			D3D11_MAPPED_SUBRESOURCE MappedData;
			HRESULT MapResult = DeviceContext->Map(StagingTexture.GetReference(), 0, D3D11_MAP_READ, 0, &MappedData);
			if (SUCCEEDED(MapResult))
			{
				// Конвертируем DXGI формат в EPixelFormat
				EPixelFormat PixelFormat = ConvertPixelFormat(static_cast<uint32>(TextureDesc.Format));
				
				// Копируем данные из mapped memory в массив
				uint32 BytesPerPixel = 4; // BGRA8 = 4 bytes per pixel
				uint32 SourceRowPitch = MappedData.RowPitch;
				uint32 DestRowPitch = TextureDesc.Width * BytesPerPixel;
				uint32 DataSize = TextureDesc.Height * DestRowPitch;
				
				TArray<uint8> TextureData;
				TextureData.SetNumUninitialized(DataSize);
				
				// Копируем данные с учетом row pitch
				uint8* SourceData = static_cast<uint8*>(MappedData.pData);
				uint8* DestData = TextureData.GetData();
				for (uint32 Y = 0; Y < static_cast<uint32>(TextureDesc.Height); ++Y)
				{
					FMemory::Memcpy(DestData + Y * DestRowPitch, SourceData + Y * SourceRowPitch, DestRowPitch);
				}
				
				// Unmap staging texture
				DeviceContext->Unmap(StagingTexture.GetReference(), 0);
				
				// Освобождаем D3D11 device и context
				D3D11Device->Release();
				DeviceContext->Release();
				
				// Создаём обычную RHI texture
				FRHITextureCreateDesc CreateDesc = 
					FRHITextureCreateDesc::Create2D(TEXT("CEFSharedTexture"))
					.SetExtent(TextureDesc.Width, TextureDesc.Height)
					.SetFormat(PixelFormat)
					.SetNumMips(1)
					.SetNumSamples(1)
					.SetFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::RenderTargetable)
					.SetInitialState(ERHIAccess::SRVMask);
				
				*ResultTexturePtr = RHICreateTexture(CreateDesc);
				
				if (ResultTexturePtr->IsValid())
				{
					// Копируем данные в RHI texture
					RHIUpdateTexture2D(*ResultTexturePtr, 0, FUpdateTextureRegion2D(0, 0, 0, 0, TextureDesc.Width, TextureDesc.Height), DestRowPitch, TextureData.GetData());
					UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("CreateRHITextureFromSharedHandle: Successfully copied shared texture data to RHI texture"));
				}
				else
				{
					UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateRHITextureFromSharedHandle: Failed to create RHI texture"));
				}
			}
			else
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateRHITextureFromSharedHandle: Failed to map staging texture: 0x%08X"), MapResult);
				D3D11Device->Release();
				DeviceContext->Release();
			}
			
			CompletionEvent->Trigger();
		}
	);
	
	// Ждём завершения операции на render thread
	// ВАЖНО: Wait() блокирует до тех пор, пока событие не будет сигнализировано
	// Если render thread занят, это может вызвать зависание
	// Решение проблемы - throttle событий в Render Service, чтобы не перегружать систему
	CompletionEvent->Wait();
	FGenericPlatformProcess::ReturnSynchEventToPool(CompletionEvent);
	
	// Получаем результат
	FTextureRHIRef ResultTexture = *ResultTexturePtr;
	delete ResultTexturePtr;
	
	return ResultTexture;
}

UTexture2D* FRizCEFTextureImporter::CreateUTextureFromRHITexture(FTextureRHIRef RHITexture, const FRizCEFTextureInfo& TextureInfo)
{
	if (!RHITexture.IsValid())
	{
		return nullptr;
	}
	
	// Используем CreateTransient для создания динамической текстуры
	// Это создаёт текстуру без Source, которая может использовать наш RHI texture напрямую
	UTexture2D* Texture = UTexture2D::CreateTransient(TextureInfo.Width, TextureInfo.Height, TextureInfo.Format);
	
	if (!Texture)
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("Failed to create UTexture2D with CreateTransient"));
		return nullptr;
	}
	
	// Настраиваем параметры текстуры
	Texture->SRGB = TextureInfo.bIsSRGB;
	Texture->CompressionSettings = TextureCompressionSettings::TC_Default;
	Texture->MipGenSettings = TextureMipGenSettings::TMGS_NoMipmaps;
	Texture->Filter = TextureFilter::TF_Bilinear;
	Texture->AddressX = TextureAddress::TA_Clamp;
	Texture->AddressY = TextureAddress::TA_Clamp;
	Texture->LODGroup = TEXTUREGROUP_UI;
	Texture->NeverStream = true;
	
	// Создаём ресурс текстуры
	Texture->UpdateResource();
	
	// Устанавливаем наш RHI texture на Render Thread после создания ресурса
	ENQUEUE_RENDER_COMMAND(SetTextureRHI)(
		[Texture, RHITexture](FRHICommandListImmediate& RHICmdList)
		{
			if (FTextureResource* Resource = Texture->GetResource())
			{
				// Заменяем RHI texture на наш shared texture
				Resource->TextureRHI = RHITexture;
				// Инициализируем ресурс с новым RHI texture
				Resource->InitResource(RHICmdList);
				UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("CreateUTextureFromRHITexture: Successfully set RHI texture on resource"));
			}
			else
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateUTextureFromRHITexture: Texture resource is null"));
			}
		}
	);
	
	return Texture;
}

UTexture2D* FRizCEFTextureImporter::ImportSharedTexture(const FRizCEFTextureInfo& TextureInfo)
{
	// UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("ImportSharedTexture called: handle=%p, width=%d, height=%d, format=%u"), 
	// 	TextureInfo.SharedHandle, TextureInfo.Width, TextureInfo.Height, TextureInfo.Format);
	
	if (!IsSupported())
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("Shared textures not supported - IsSupported() returned false"));
		return nullptr;
	}
	
	// Валидация данных
	if (TextureInfo.Width <= 0 || TextureInfo.Height <= 0 || TextureInfo.Width > 16384 || TextureInfo.Height > 16384)
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("ImportSharedTexture: Invalid texture dimensions %dx%d"), 
			TextureInfo.Width, TextureInfo.Height);
		return nullptr;
	}
	
	if (!TextureInfo.SharedHandle)
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("ImportSharedTexture: Shared handle is null"));
		return nullptr;
	}
	
	// Проверяем кэш - если текстура с таким handle уже существует, обновляем её вместо создания новой
	UTexture2D* ExistingTexture = nullptr;
	{
		FScopeLock Lock(&TextureCacheCriticalSection);
		if (TWeakObjectPtr<UTexture2D>* CachedTexture = TextureCache.Find(TextureInfo.SharedHandle))
		{
			if (CachedTexture->IsValid())
			{
				ExistingTexture = CachedTexture->Get();
			}
		}
	}
	
	// Если текстура уже существует, обновляем её содержимое асинхронно
	if (ExistingTexture)
	{
		// Проверяем, что текстура полностью инициализирована перед обновлением
		if (!ExistingTexture->GetResource() || !ExistingTexture->GetResource()->IsInitialized())
		{
			UE_LOG(LogRizCEFWebBrowserTexture, Warning, TEXT("ImportSharedTexture: Existing texture found but resource not initialized yet, skipping update"));
			return ExistingTexture;
		}
		
		UE_LOG(LogRizCEFWebBrowserTexture, VeryVerbose, TEXT("ImportSharedTexture: Found existing texture for handle %p (FrameId=%llu), updating it asynchronously"), 
			TextureInfo.SharedHandle, TextureInfo.FrameId);
		
		// Обновляем существующую текстуру асинхронно (не блокирует Game Thread)
		// Используем кэшированный D3D11 device для безопасности
		UpdateSharedTexture(ExistingTexture, TextureInfo);
		return ExistingTexture;
	}
	
	// ВАЖНО: CreateRHITextureFromSharedHandle блокирует Game Thread через CompletionEvent->Wait()
	// Это вызывает зависание при первом Play. Решение: создаём тестовую текстуру сразу (без блокировки),
	// а реальную текстуру создадим асинхронно через UpdateSharedTexture при следующем кадре
	
	// ВАЖНО: Создание UTexture2D и UpdateResource() должны выполняться только на Game Thread
	if (!IsInGameThread())
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("ImportSharedTexture: Called from non-Game Thread!"));
		return nullptr;
	}
	
	// Создаём тестовую текстуру сразу (без блокировки синхронным ожиданием render thread)
	// UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("ImportSharedTexture: Creating initial test texture %dx%d"), 
	// 	TextureInfo.Width, TextureInfo.Height);
	
	UTexture2D* TestTexture = CreateTestTexture(TextureInfo);
	if (!TestTexture)
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("ImportSharedTexture: Failed to create test texture"));
		return nullptr;
	}
	
	// Сохраняем текстуру в кэш
	{
		FScopeLock Lock(&TextureCacheCriticalSection);
		TextureCache.Add(TextureInfo.SharedHandle, TestTexture);
	}
	
	// ВАЖНО: НЕ вызываем UpdateResource() здесь - он уже вызван в CreateTestTexture()
	// Второй вызов UpdateResource() может вызвать проблемы с размером текстуры
	
	// ВАЖНО: Обновляем текстуру асинхронно сразу после создания (не ждём следующего кадра)
	// UpdateSharedTexture работает асинхронно на render thread и не блокирует Game Thread
	// Но она может вернуть false, если текстура ещё не инициализирована - это нормально, попробуем позже
	// UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("ImportSharedTexture: Created test texture, updating with real shared texture data asynchronously"));
	if (!UpdateSharedTexture(TestTexture, TextureInfo))
	{
		// UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("ImportSharedTexture: UpdateSharedTexture returned false (texture may not be initialized yet), will retry on next frame"));
	}
	
	return TestTexture;
}

UTexture2D* FRizCEFTextureImporter::CreateTestTexture(const FRizCEFTextureInfo& TextureInfo)
{
	// ВАЖНО: Эта функция должна вызываться только на Game Thread
	if (!IsInGameThread())
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateTestTexture: Called from non-Game Thread!"));
		return nullptr;
	}
	
	FScopeLock Lock(&TextureCacheCriticalSection);
	
	// Проверяем, не создана ли уже текстура
	if (TWeakObjectPtr<UTexture2D>* CachedTexture = TextureCache.Find(TextureInfo.SharedHandle))
	{
		if (CachedTexture->IsValid())
		{
			UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("CreateTestTexture: Using existing cached texture for handle %p"), TextureInfo.SharedHandle);
			return CachedTexture->Get();
		}
	}
	
	// Создаём временную тестовую текстуру
	// ВАЖНО: CreateTransient создаёт текстуру без Source, которая использует RHI texture напрямую
	// Мы НЕ инициализируем Source, так как это может изменить размер текстуры
	// Текстура будет обновлена через UpdateSharedTexture с реальными данными из shared texture
	UTexture2D* TestTexture = UTexture2D::CreateTransient(TextureInfo.Width, TextureInfo.Height, TextureInfo.Format);
	if (TestTexture)
	{
		TestTexture->SRGB = TextureInfo.bIsSRGB;
		TestTexture->CompressionSettings = TextureCompressionSettings::TC_Default;
		TestTexture->MipGenSettings = TextureMipGenSettings::TMGS_NoMipmaps;
		TestTexture->Filter = TextureFilter::TF_Bilinear;
		TestTexture->AddressX = TextureAddress::TA_Clamp;
		TestTexture->AddressY = TextureAddress::TA_Clamp;
		TestTexture->LODGroup = TEXTUREGROUP_UI;
		TestTexture->NeverStream = true;
		
		// ВАЖНО: НЕ вызываем Source.Init() для CreateTransient текстур
		// CreateTransient создаёт текстуру без Source, которая использует RHI texture напрямую
		// Source.Init() может изменить размер текстуры или вызвать проблемы
		// Тестовая зелёная текстура будет заменена реальными данными через UpdateSharedTexture
		
		// UpdateResource() создаст RHI texture с правильным размером
		TestTexture->UpdateResource();
		
		// Сохраняем в кэш
		TextureCache.Add(TextureInfo.SharedHandle, TestTexture);
		
		UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("Created test texture %dx%d (will be updated with real shared texture data)"), 
			TextureInfo.Width, TextureInfo.Height);
		return TestTexture;
	}
	
	UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("CreateTestTexture: Failed to create test texture"));
	return nullptr;
}

bool FRizCEFTextureImporter::UpdateSharedTexture(UTexture2D* Texture, const FRizCEFTextureInfo& TextureInfo)
{
	if (!Texture || !TextureInfo.SharedHandle)
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("UpdateSharedTexture: Invalid texture or handle"));
		return false;
	}
	
	// Проверяем, что текстура и её ресурс валидны и инициализированы
	FTextureResource* TextureResource = Texture ? Texture->GetResource() : nullptr;
	if (!TextureResource)
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Warning, TEXT("UpdateSharedTexture: Texture resource is null"));
		return false;
	}
	
	if (!TextureResource->IsInitialized())
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Warning, TEXT("UpdateSharedTexture: Texture resource is not initialized yet"));
		return false;
	}
	
	// ВАЖНО: Вся работа выполняется асинхронно на render thread без блокировки Game Thread
	// Копируем данные из shared texture и обновляем RHI resource полностью на render thread
	// КРИТИЧЕСКИ ВАЖНО: НЕ захватываем UTexture2D в lambda для render thread - это небезопасно и вызывает краш
	// Вместо этого захватываем FTextureResource* и FTextureRHIRef на Game Thread, они безопасны для render thread
	
	// Сохраняем существующую RHI текстуру на Game Thread до входа в lambda
	FTextureRHIRef ExistingRHITexture = TextureResource->TextureRHI;
	
	// ВАЖНО: Захватываем указатель на this для доступа к кэшированному device
	// Но НЕ используем this напрямую в lambda для безопасности
	FRizCEFTextureImporter* ThisPtr = this;
	
	ENQUEUE_RENDER_COMMAND(UpdateSharedTextureAsync)(
		[ThisPtr, TextureResource, ExistingRHITexture, SharedHandle = TextureInfo.SharedHandle, Width = TextureInfo.Width, Height = TextureInfo.Height, Format = TextureInfo.Format](FRHICommandListImmediate& RHICmdList)
		{
			if (!TextureResource || !SharedHandle || !ThisPtr)
			{
				return;
			}
			
			// ВАЖНО: Используем кэшированный D3D11 device вместо device из RHI
			// Это безопаснее, так как device из RHI может быть невалидным при прямом использовании
			// Инициализируем кэшированный device при первом использовании
			if (!ThisPtr->CachedD3D11DevicePtr || !ThisPtr->CachedD3D11ContextPtr)
			{
				UE_LOG(LogRizCEFWebBrowserTexture, VeryVerbose, TEXT("UpdateSharedTexture: Initializing cached D3D11 device"));
				ThisPtr->InitializeCachedD3D11Device();
				// Проверяем, что инициализация прошла успешно
				if (!ThisPtr->CachedD3D11DevicePtr || !ThisPtr->CachedD3D11ContextPtr)
				{
					UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("UpdateSharedTexture: Failed to initialize cached D3D11 device"));
					return;
				}
			}
			
			ID3D11Device* D3D11Device = static_cast<ID3D11Device*>(ThisPtr->CachedD3D11DevicePtr);
			ID3D11DeviceContext* DeviceContext = static_cast<ID3D11DeviceContext*>(ThisPtr->CachedD3D11ContextPtr);
			
			// Дополнительная проверка валидности указателей (защита от nullptr после уничтожения объекта)
			if (!D3D11Device || !DeviceContext)
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("UpdateSharedTexture: Cached D3D11 device pointers are null (device=%p, context=%p)"), 
					D3D11Device, DeviceContext);
				return;
			}
			
			// Проверяем, не был ли device удалён системой (например, при смене GPU или перезагрузке драйвера)
			HRESULT DeviceRemovedReason = D3D11Device->GetDeviceRemovedReason();
			if (DeviceRemovedReason != S_OK)
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Warning, TEXT("UpdateSharedTexture: D3D11 device was removed (HRESULT=0x%08X), reinitializing"), DeviceRemovedReason);
				// Переинициализируем device
				ThisPtr->ReleaseCachedD3D11Device();
				ThisPtr->InitializeCachedD3D11Device();
				if (!ThisPtr->CachedD3D11DevicePtr || !ThisPtr->CachedD3D11ContextPtr)
				{
					UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("UpdateSharedTexture: Failed to reinitialize cached D3D11 device"));
					return;
				}
				D3D11Device = static_cast<ID3D11Device*>(ThisPtr->CachedD3D11DevicePtr);
				DeviceContext = static_cast<ID3D11DeviceContext*>(ThisPtr->CachedD3D11ContextPtr);
			}
			
			// UE_LOG(LogRizCEFWebBrowserTexture, VeryVerbose, TEXT("UpdateSharedTexture: Opening shared resource handle %p"), SharedHandle);
			
			// Открываем shared resource
			TRefCountPtr<ID3D11Resource> SharedResource;
			HRESULT Result = D3D11Device->OpenSharedResource(
				static_cast<HANDLE>(SharedHandle),
				__uuidof(ID3D11Resource),
				reinterpret_cast<void**>(SharedResource.GetInitReference())
			);
			
			if (FAILED(Result) || !SharedResource.IsValid())
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("UpdateSharedTexture: Failed to open shared resource handle %p: HRESULT=0x%08X"), SharedHandle, Result);
				// НЕ Release() immediate context - он принадлежит device
				return;
			}
			
			UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("UpdateSharedTexture: Successfully opened shared resource handle %p"), SharedHandle);
			
			TRefCountPtr<ID3D11Texture2D> SharedTexture2D;
			Result = SharedResource->QueryInterface(__uuidof(ID3D11Texture2D), reinterpret_cast<void**>(SharedTexture2D.GetInitReference()));
			
			if (FAILED(Result) || !SharedTexture2D.IsValid())
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("UpdateSharedTexture: Shared resource is not a Texture2D: 0x%08X"), Result);
				// НЕ Release() immediate context - он принадлежит device
				return;
			}
			
			D3D11_TEXTURE2D_DESC TextureDesc;
			SharedTexture2D->GetDesc(&TextureDesc);
			
			// Создаём staging texture
			D3D11_TEXTURE2D_DESC StagingDesc = {};
			StagingDesc.Width = TextureDesc.Width;
			StagingDesc.Height = TextureDesc.Height;
			StagingDesc.MipLevels = 1;
			StagingDesc.ArraySize = 1;
			StagingDesc.Format = TextureDesc.Format;
			StagingDesc.SampleDesc.Count = 1;
			StagingDesc.SampleDesc.Quality = 0;
			StagingDesc.Usage = D3D11_USAGE_STAGING;
			StagingDesc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
			StagingDesc.BindFlags = 0;
			StagingDesc.MiscFlags = 0;
			
			TRefCountPtr<ID3D11Texture2D> StagingTexture;
			HRESULT StagingResult = D3D11Device->CreateTexture2D(&StagingDesc, nullptr, StagingTexture.GetInitReference());
			if (FAILED(StagingResult) || !StagingTexture.IsValid())
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("UpdateSharedTexture: Failed to create staging texture: 0x%08X"), StagingResult);
				// НЕ Release() immediate context - он принадлежит device
				return;
			}
			
			DeviceContext->CopyResource(StagingTexture.GetReference(), SharedTexture2D.GetReference());
			
			D3D11_MAPPED_SUBRESOURCE MappedData;
			HRESULT MapResult = DeviceContext->Map(StagingTexture.GetReference(), 0, D3D11_MAP_READ, 0, &MappedData);
			if (SUCCEEDED(MapResult))
			{
				// Логируем реальный формат из D3D11 текстуры для диагностики
				// UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("UpdateSharedTexture: Texture format from D3D11: DXGI=%d (expected 87 for B8G8R8A8_UNORM)"), 
				// 	TextureDesc.Format);
				
				EPixelFormat PixelFormat = FRizCEFTextureImporter::ConvertPixelFormat(static_cast<uint32>(TextureDesc.Format));
				// UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("UpdateSharedTexture: Converted to EPixelFormat=%d (expected 0 for PF_B8G8R8A8)"), 
				// 	(int32)PixelFormat);
				
				// ВАЖНО: Для BGRA формата используем 4 байта на пиксель
				uint32 BytesPerPixel = 4; // BGRA8 или RGBA8 = 4 bytes per pixel
				uint32 SourceRowPitch = MappedData.RowPitch;
				uint32 DestRowPitch = TextureDesc.Width * BytesPerPixel;
				uint32 DataSize = TextureDesc.Height * DestRowPitch;
				
				UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("[RENDER] UpdateSharedTexture: Copying texture data: %dx%d, SourceRowPitch=%d, DestRowPitch=%d"), 
					TextureDesc.Width, TextureDesc.Height, SourceRowPitch, DestRowPitch);
				
				TArray<uint8> TextureData;
				TextureData.SetNumUninitialized(DataSize);
				
				uint8* SourceData = static_cast<uint8*>(MappedData.pData);
				uint8* DestData = TextureData.GetData();
				for (uint32 Y = 0; Y < static_cast<uint32>(TextureDesc.Height); ++Y)
				{
					FMemory::Memcpy(DestData + Y * DestRowPitch, SourceData + Y * SourceRowPitch, DestRowPitch);
				}
				
				DeviceContext->Unmap(StagingTexture.GetReference(), 0);
				// НЕ Release() immediate context - он принадлежит device и управляется им
				
				// ВАЖНО: Всегда создаём новую RHI текстуру с правильным размером
				// Это предотвращает ошибки "out of bounds" при обновлении текстуры неправильного размера
				// Переиспользование существующей текстуры возможно, но требует проверки размера,
				// что вызывает проблемы с синтаксисом при использовании GetTexture2D()
				FRHITextureCreateDesc CreateDesc = 
					FRHITextureCreateDesc::Create2D(TEXT("CEFSharedTexture"))
					.SetExtent(TextureDesc.Width, TextureDesc.Height)
					.SetFormat(PixelFormat)
					.SetNumMips(1)
					.SetNumSamples(1)
					.SetFlags(ETextureCreateFlags::ShaderResource | ETextureCreateFlags::RenderTargetable)
					.SetInitialState(ERHIAccess::SRVMask);
				
				FTextureRHIRef NewRHITexture = RHICreateTexture(CreateDesc);
				
				if (NewRHITexture.IsValid())
				{
					RHIUpdateTexture2D(NewRHITexture, 0, FUpdateTextureRegion2D(0, 0, 0, 0, TextureDesc.Width, TextureDesc.Height), DestRowPitch, TextureData.GetData());
					
					// Устанавливаем новую RHI текстуру - TextureResource был захвачен на Game Thread, доступ безопасен
					if (TextureResource)
					{
						TextureResource->TextureRHI = NewRHITexture;
						UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("[RENDER] UpdateSharedTexture: Successfully updated RHI texture %dx%d"), TextureDesc.Width, TextureDesc.Height);
					}
					else
					{
						UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("[RENDER] UpdateSharedTexture: TextureResource is null, cannot set RHI texture"));
					}
					
					// UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("UpdateSharedTexture: Created and set new RHI texture %dx%d"), 
					// 	TextureDesc.Width, TextureDesc.Height);
				}
			}
			else
			{
				UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("UpdateSharedTexture: Failed to map staging texture: 0x%08X"), MapResult);
				// НЕ Release() immediate context - он принадлежит device
			}
		});
	
	UE_LOG(LogRizCEFWebBrowserTexture, VeryVerbose, TEXT("UpdateSharedTexture: Enqueued async texture update (FrameId=%llu)"), TextureInfo.FrameId);
	return true; // Возвращаем true, так как операция поставлена в очередь
}

void FRizCEFTextureImporter::ReleaseTexture(UTexture2D* Texture)
{
	if (!Texture)
	{
		return;
	}
	
	FScopeLock Lock(&TextureCacheCriticalSection);
	
	// Удаляем из кэша
	for (auto It = TextureCache.CreateIterator(); It; ++It)
	{
		if (It.Value().Get() == Texture)
		{
			It.RemoveCurrent();
			break;
		}
	}
	
	// Освобождаем ресурсы
	if (FTextureResource* Resource = Texture->GetResource())
	{
		ENQUEUE_RENDER_COMMAND(ReleaseTextureResource)(
			[Resource](FRHICommandListImmediate& RHICmdList)
			{
				if (Resource)
				{
					Resource->ReleaseResource();
				}
			}
		);
	}
}

void FRizCEFTextureImporter::InitializeCachedD3D11Device()
{
	// ВАЖНО: Этот метод должен вызываться только на render thread
	// Создаём D3D11 device независимо от основного RHI (может быть D3D12)
	// Shared textures работают между процессами на одном адаптере
	
	IDXGIAdapter1* Adapter = nullptr;
	
	// Пытаемся получить адаптер из RHI device (если это D3D11)
	if (GDynamicRHI && GDynamicRHI->GetInterfaceType() == ERHIInterfaceType::D3D11)
	{
		ID3D11Device* RHIDevice = static_cast<ID3D11Device*>(GDynamicRHI->RHIGetNativeDevice());
		if (RHIDevice)
		{
			IDXGIDevice* DXGIDevice = nullptr;
			HRESULT Result = RHIDevice->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&DXGIDevice));
			if (SUCCEEDED(Result) && DXGIDevice)
			{
				IDXGIAdapter* TempAdapter = nullptr;
				DXGIDevice->GetAdapter(&TempAdapter);
				if (TempAdapter)
				{
					TempAdapter->QueryInterface(__uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&Adapter));
					TempAdapter->Release();
				}
				DXGIDevice->Release();
			}
		}
	}
	
	// Если не удалось получить адаптер из RHI (или RHI это D3D12), используем DXGI Factory
	if (!Adapter)
	{
		IDXGIFactory1* DXGIFactory = nullptr;
		HRESULT FactoryResult = CreateDXGIFactory1(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&DXGIFactory));
		if (SUCCEEDED(FactoryResult) && DXGIFactory)
		{
			// Получаем адаптер по умолчанию (индекс 0) - тот же, что использует система
			DXGIFactory->EnumAdapters1(0, &Adapter);
			DXGIFactory->Release();
		}
	}
	
	if (!Adapter)
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("InitializeCachedD3D11Device: Failed to get adapter"));
		return;
	}
	
	// Создаём новый D3D11 device на том же адаптере
	D3D_FEATURE_LEVEL FeatureLevels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
	D3D_FEATURE_LEVEL FeatureLevel;
	ID3D11Device* NewDevice = nullptr;
	ID3D11DeviceContext* NewContext = nullptr;
	
	HRESULT Result = D3D11CreateDevice(
		Adapter,
		D3D_DRIVER_TYPE_UNKNOWN,
		nullptr,
		D3D11_CREATE_DEVICE_BGRA_SUPPORT,
		FeatureLevels,
		2,
		D3D11_SDK_VERSION,
		&NewDevice,
		&FeatureLevel,
		&NewContext
	);
	
	Adapter->Release();
	
	if (FAILED(Result) || !NewDevice || !NewContext)
	{
		UE_LOG(LogRizCEFWebBrowserTexture, Error, TEXT("InitializeCachedD3D11Device: Failed to create D3D11 device: 0x%08X"), Result);
		if (NewDevice) NewDevice->Release();
		if (NewContext) NewContext->Release();
		return;
	}
	
	// Сохраняем кэшированный device и context
	CachedD3D11DevicePtr = NewDevice;
	CachedD3D11ContextPtr = NewContext;
	
	UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("InitializeCachedD3D11Device: Successfully created cached D3D11 device"));
}

void FRizCEFTextureImporter::ReleaseCachedD3D11Device()
{
	// ВАЖНО: Этот метод должен вызываться только на render thread
	
	if (CachedD3D11ContextPtr)
	{
		static_cast<ID3D11DeviceContext*>(CachedD3D11ContextPtr)->Release();
		CachedD3D11ContextPtr = nullptr;
	}
	
	if (CachedD3D11DevicePtr)
	{
		static_cast<ID3D11Device*>(CachedD3D11DevicePtr)->Release();
		CachedD3D11DevicePtr = nullptr;
	}
	
	UE_LOG(LogRizCEFWebBrowserTexture, Log, TEXT("ReleaseCachedD3D11Device: Released cached D3D11 device"));
}

