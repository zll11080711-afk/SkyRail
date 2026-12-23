#pragma once
#include "CoreMinimal.h"
#include "Internationalization/Culture.h"
#include "Internationalization/Internationalization.h"

DECLARE_LOG_CATEGORY_EXTERN(LogSkyRail,Log,All);

namespace SR
{
inline bool Chinese(){return FInternationalization::Get().GetCurrentLanguage()->GetTwoLetterISOLanguageName()==TEXT("zh");}
inline FString L(const TCHAR* Zh,const TCHAR* En){return Chinese()?Zh:En;}
inline FText Label(const TCHAR* Zh,const TCHAR* En){return FText::FromString(L(Zh,En));}
template<class T>
T* Asset(const FString& Name,const TCHAR* Folder=TEXT("/SkyRail/"))
{
    const FString Path=FString(Folder)+Name+TEXT(".")+Name;
    return LoadObject<T>(nullptr,*Path);
}
template<class T>
UClass* Vanilla(const FString& Name)
{
    FString Path=TEXT("/Game/FactoryGame/")+Name+TEXT(".")+FPaths::GetCleanFilename(Name)+TEXT("_C");
    return LoadClass<T>(nullptr,*Path);
}
}
