// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "GenerateParitySceneCommandlet.generated.h"

class UMaterial;
class UMaterialInstanceConstant;
class UMaterialInterface;
class UStaticMesh;
struct FMeshDescription;

/**
 * Generates real Nanite high-poly static meshes, PBR opaque & masked materials,
 * material instances, and the /Game/Maps/NaniteLumenBench.umap benchmark level.
 *
 * Usage:
 *   UnrealEditor-Cmd MobileParityBench.uproject -run=GenerateParityScene -unattended -nop4
 */
UCLASS()
class UGenerateParitySceneCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UGenerateParitySceneCommandlet();
	virtual int32 Main(const FString& Params) override;

private:
	static UPackage* CreateCleanPackage(const TCHAR* PackagePath, FName& OutAssetName);
	static bool SaveAssetPackage(UPackage* Package, UObject* Asset, bool bIsMap = false);

	static UMaterial* CreateParityBaseMaterial(const TCHAR* PackagePath);
	static UMaterial* CreateParityMaskedMaterial(const TCHAR* PackagePath);
	static UMaterialInstanceConstant* CreateMaterialInstance(
		const TCHAR* PackagePath,
		UMaterialInterface* ParentMat,
		const FLinearColor& BaseColor,
		float Roughness,
		float Metallic,
		const FLinearColor& EmissiveColor = FLinearColor::Black,
		float EmissiveStrength = 0.0f);

	static UStaticMesh* CreateNaniteStaticMesh(
		const TCHAR* PackagePath,
		const FMeshDescription& MeshDesc,
		UMaterialInterface* DefaultMaterial);

	static int32 BuildNaniteSculptureMesh(FMeshDescription& OutMeshDesc);
	static int32 BuildNaniteColumnMesh(FMeshDescription& OutMeshDesc);
	static int32 BuildNaniteWallMesh(FMeshDescription& OutMeshDesc);
};
