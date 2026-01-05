// Copyright 2025 Riz. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "RizCEFWebBrowserTexture.h" // Для определения RIZCEFWEB_BROWSERTEXTURE_API
#include "RHI.h"
#include "RHIResources.h"
#include "RHICommandList.h"
#include "TextureResource.h"
#include "Windows/WindowsHWrapper.h"

// Лог категория объявлена в RizCEFWebBrowserTexture.h

// Структура для передачи информации о текстуре
// Примечание: API макросы не используются для структур
struct FRizCEFTextureInfo
{
	void* SharedHandle;      // HANDLE из CEF процесса
	int32 Width;             // Ширина текстуры
	int32 Height;            // Высота текстуры
	EPixelFormat Format;     // Формат пикселей
	uint64 FrameId;          // Идентификатор кадра
	bool bHasAlpha;          // Есть альфа-канал
	bool bIsSRGB;            // SRGB пространство
};

// Класс для импорта shared D3D11 текстур
class RIZCEFWEB_BROWSERTEXTURE_API FRizCEFTextureImporter
{
public:
	FRizCEFTextureImporter();
	~FRizCEFTextureImporter();
	
	// Импортировать shared texture из CEF процесса
	class UTexture2D* ImportSharedTexture(const FRizCEFTextureInfo& TextureInfo);
	
	// Обновить существующую текстуру
	bool UpdateSharedTexture(class UTexture2D* Texture, const FRizCEFTextureInfo& TextureInfo);
	
	// Освободить ресурсы
	void ReleaseTexture(class UTexture2D* Texture);
	
	// Проверить доступность D3D11 shared resources
	static bool IsSupported();
	
	// Конвертировать формат пикселей (публичный статический метод для использования вне класса)
	static EPixelFormat ConvertPixelFormat(uint32 DxgiFormat);
	
private:
	// Создать RHI texture из shared handle
	FTextureRHIRef CreateRHITextureFromSharedHandle(const FRizCEFTextureInfo& TextureInfo);
	
	// Создать UTexture2D из RHI texture
	class UTexture2D* CreateUTextureFromRHITexture(FTextureRHIRef RHITexture, const FRizCEFTextureInfo& TextureInfo);
	
	// Создать тестовую текстуру (должен вызываться только на Game Thread)
	class UTexture2D* CreateTestTexture(const FRizCEFTextureInfo& TextureInfo);
	
	// Кэш текстур по handle
	TMap<void*, TWeakObjectPtr<class UTexture2D>> TextureCache;
	
	// D3D11 device и context (кэшированные для работы с shared textures)
	// ВАЖНО: Создаются на том же адаптере, что и RHI device, но это отдельный device для безопасности
	// Храним как void* чтобы не включать d3d11.h в публичный заголовок
	void* CachedD3D11DevicePtr; // ID3D11Device* (кэшированный device для shared textures)
	void* CachedD3D11ContextPtr; // ID3D11DeviceContext* (кэшированный context)
	
	// Инициализировать кэшированный D3D11 device (вызывается на render thread)
	void InitializeCachedD3D11Device();
	
	// Очистить кэшированный D3D11 device (вызывается на render thread)
	void ReleaseCachedD3D11Device();
	
	// Синхронизация
	FCriticalSection TextureCacheCriticalSection;
};

