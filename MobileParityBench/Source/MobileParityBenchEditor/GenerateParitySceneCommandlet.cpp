// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

#include "GenerateParitySceneCommandlet.h"

#include "AssetCompilingManager.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Components/DirectionalLightComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/DirectionalLight.h"
#include "Engine/PostProcessVolume.h"
#include "Engine/Scene.h"
#include "Engine/SkyLight.h"
#include "Engine/StaticMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/WorldSettings.h"
#include "HAL/FileManager.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionAbs.h"
#include "Materials/MaterialExpressionComponentMask.h"
#include "Materials/MaterialExpressionFrac.h"
#include "Materials/MaterialExpressionMax.h"
#include "Materials/MaterialExpressionMultiply.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionStep.h"
#include "Materials/MaterialExpressionSubtract.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialInstanceConstant.h"
#include "MeshDescription.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "MobileParityBenchActor.h"
#include "MobileParityBenchGameMode.h"
#include "StaticMeshAttributes.h"
#include "UObject/Package.h"
#include "UObject/SavePackage.h"

DEFINE_LOG_CATEGORY_STATIC(LogParitySceneGen, Log, All);

namespace
{
	struct FProceduralMeshHelper
	{
		FMeshDescription& MeshDesc;
		FStaticMeshAttributes Attributes;
		TVertexAttributesRef<FVector3f> VertexPositions;
		TVertexInstanceAttributesRef<FVector3f> VertexNormals;
		TVertexInstanceAttributesRef<FVector2f> VertexUVs;
		TVertexInstanceAttributesRef<FVector4f> VertexColors;
		FPolygonGroupID PolygonGroupID;
		int32 TriangleCount = 0;

		explicit FProceduralMeshHelper(FMeshDescription& InMeshDesc)
			: MeshDesc(InMeshDesc)
			, Attributes(InMeshDesc)
		{
			Attributes.Register();
			VertexPositions = Attributes.GetVertexPositions();
			VertexNormals = Attributes.GetVertexInstanceNormals();
			VertexUVs = Attributes.GetVertexInstanceUVs();
			VertexUVs.SetNumChannels(1);
			VertexColors = Attributes.GetVertexInstanceColors();

			PolygonGroupID = MeshDesc.CreatePolygonGroup();
			Attributes.GetPolygonGroupMaterialSlotNames()[PolygonGroupID] = FName(TEXT("MaterialSlot0"));
		}

		FVertexID AddVertex(const FVector3f& Pos)
		{
			const FVertexID VID = MeshDesc.CreateVertex();
			VertexPositions[VID] = Pos;
			return VID;
		}

		FVertexInstanceID AddVertexInstance(FVertexID VID, const FVector3f& Normal, const FVector2f& UV)
		{
			const FVertexInstanceID VIID = MeshDesc.CreateVertexInstance(VID);
			VertexNormals[VIID] = Normal.GetSafeNormal();
			VertexUVs.Set(VIID, 0, UV);
			VertexColors[VIID] = FVector4f(1.0f, 1.0f, 1.0f, 1.0f);
			return VIID;
		}

		// UE left-handed front-face normal is CrossProduct(P2 - P0, P1 - P0).
		// Auto-orient each triangle against OutwardHint so meshes are always watertight & outward-facing.
		void AddOrientedTriangle(
			FVertexInstanceID VI0,
			FVertexInstanceID VI1,
			FVertexInstanceID VI2,
			const FVector3f& P0,
			const FVector3f& P1,
			const FVector3f& P2,
			const FVector3f& OutwardHint)
		{
			const FVector3f GeoNormal = FVector3f::CrossProduct(P2 - P0, P1 - P0);
			if (GeoNormal.SizeSquared() < 1e-10f)
			{
				return;
			}

			if (FVector3f::DotProduct(GeoNormal, OutwardHint) < 0.0f)
			{
				Swap(VI1, VI2);
			}

			const FVertexInstanceID TriVIs[3] = { VI0, VI1, VI2 };
			MeshDesc.CreateTriangle(PolygonGroupID, TriVIs);
			++TriangleCount;
		}
	};

	static FVector3f EvalTorusKnotCenter(float U)
	{
		const float P = 3.0f;
		const float Q = 5.0f;
		const float RMajor = 68.0f;
		const float RMinor = 26.0f;
		const float R = RMajor + RMinor * FMath::Cos(Q * U);
		return FVector3f(
			R * FMath::Cos(P * U),
			R * FMath::Sin(P * U),
			RMinor * 1.45f * FMath::Sin(Q * U));
	}

	static FVector3f EvalTorusKnotSurface(float U, float V, FVector3f& OutCenter)
	{
		OutCenter = EvalTorusKnotCenter(U);

		const float Eps = 1e-3f;
		const FVector3f Tangent = (EvalTorusKnotCenter(U + Eps) - EvalTorusKnotCenter(U - Eps)).GetSafeNormal();
		FVector3f Ref = OutCenter.GetSafeNormal();
		if (FMath::Abs(FVector3f::DotProduct(Tangent, Ref)) > 0.95f)
		{
			Ref = FVector3f(0.0f, 0.0f, 1.0f);
		}
		const FVector3f Binormal = FVector3f::CrossProduct(Tangent, Ref).GetSafeNormal();
		const FVector3f Normal = FVector3f::CrossProduct(Binormal, Tangent).GetSafeNormal();

		// Multi-frequency sculpted flutes & organic ribbing for rich Nanite micro-triangle detail
		const float TubeRadius =
			14.5f
			+ 2.4f * FMath::Cos(6.0f * V + 3.0f * U)
			+ 0.9f * FMath::Sin(14.0f * V - 5.0f * U)
			+ 0.45f * FMath::Cos(24.0f * U);

		return OutCenter + TubeRadius * (FMath::Cos(V) * Normal + FMath::Sin(V) * Binormal);
	}

	static float EvalColumnRadius(float Theta, float Z)
	{
		// Base plinth + torus moldings (0..48 cm)
		if (Z < 16.0f)
		{
			return 46.0f;
		}
		if (Z < 30.0f)
		{
			const float Alpha = (Z - 16.0f) / 14.0f;
			return FMath::Lerp(45.5f, 39.5f, Alpha) + 2.2f * FMath::Sin(Alpha * PI);
		}
		if (Z < 48.0f)
		{
			const float Alpha = (Z - 30.0f) / 18.0f;
			return FMath::Lerp(39.5f, 34.0f, Alpha) + 1.4f * FMath::Sin(Alpha * PI);
		}

		// Capital echinus + abacus (432..480 cm)
		if (Z > 462.0f)
		{
			return 46.0f;
		}
		if (Z > 432.0f)
		{
			const float Alpha = (Z - 432.0f) / 30.0f;
			const float Smooth = Alpha * Alpha * (3.0f - 2.0f * Alpha);
			return FMath::Lerp(30.5f, 45.0f, Smooth) + 1.5f * FMath::Sin(Alpha * PI);
		}

		// Main classical fluted shaft (48..432 cm) with subtle entasis taper + 24 concave flutes
		const float ShaftT = (Z - 48.0f) / (432.0f - 48.0f);
		const float Entasis = 1.6f * FMath::Sin(ShaftT * PI);
		const float BaseR = FMath::Lerp(34.0f, 30.5f, ShaftT) + Entasis;

		const float EndFade = FMath::Min(
			FMath::Clamp((Z - 48.0f) / 18.0f, 0.0f, 1.0f),
			FMath::Clamp((432.0f - Z) / 18.0f, 0.0f, 1.0f));
		const float FluteWave = FMath::Abs(FMath::Sin(12.0f * Theta)); // 24 concave flutes around circumference
		const float FluteDepth = 2.6f * EndFade * FMath::Pow(FluteWave, 0.75f);

		return BaseR - FluteDepth;
	}

	static float EvalWallCofferRelief(float U, float V)
	{
		// 3x3 beveled architectural coffered panels with outer frame border
		if (U < 0.06f || U > 0.94f || V < 0.06f || V > 0.94f)
		{
			return 0.0f;
		}

		const float CellU = FMath::Frac(U * 3.0f);
		const float CellV = FMath::Frac(V * 3.0f);
		const float DistEdge = FMath::Min(FMath::Min(CellU, 1.0f - CellU), FMath::Min(CellV, 1.0f - CellV));

		// Stepped architectural bevel recess inside each cell (0..3.6 cm depth)
		const float OuterRecess = FMath::SmoothStep(0.08f, 0.16f, DistEdge) * 2.2f;
		const float InnerRecess = FMath::SmoothStep(0.22f, 0.29f, DistEdge) * 1.4f;
		return OuterRecess + InnerRecess;
	}
}

UGenerateParitySceneCommandlet::UGenerateParitySceneCommandlet()
{
	IsClient = false;
	IsEditor = true;
	IsServer = false;
	LogToConsole = true;
}

UPackage* UGenerateParitySceneCommandlet::CreateCleanPackage(const TCHAR* PackagePath, FName& OutAssetName)
{
	OutAssetName = FName(*FPackageName::GetShortName(PackagePath));
	UPackage* Package = CreatePackage(PackagePath);
	if (UObject* Existing = StaticFindObjectFast(UObject::StaticClass(), Package, OutAssetName))
	{
		Existing->ClearFlags(RF_Public | RF_Standalone);
		Existing->Rename(nullptr, GetTransientPackage(), REN_DontCreateRedirectors | REN_NonTransactional);
	}
	Package->MarkPackageDirty();
	return Package;
}

bool UGenerateParitySceneCommandlet::SaveAssetPackage(UPackage* Package, UObject* Asset, bool bIsMap)
{
	if (!Package || !Asset)
	{
		return false;
	}

	Asset->MarkPackageDirty();
	FAssetRegistryModule::AssetCreated(Asset);

	const FString& Ext = bIsMap ? FPackageName::GetMapPackageExtension() : FPackageName::GetAssetPackageExtension();
	const FString Filename = FPackageName::LongPackageNameToFilename(Package->GetName(), Ext);
	const FString TargetDir = FPaths::GetPath(Filename);
	if (!TargetDir.IsEmpty())
	{
		IFileManager::Get().MakeDirectory(*TargetDir, true);
	}

	FSavePackageArgs SaveArgs;
	SaveArgs.TopLevelFlags = RF_Public | RF_Standalone;
	SaveArgs.SaveFlags = SAVE_NoError;
	SaveArgs.bSlowTask = false;
	SaveArgs.bWarnOfLongFilename = false;

	const bool bSaved = UPackage::SavePackage(Package, Asset, *Filename, SaveArgs);
	UE_LOG(LogParitySceneGen, Display, TEXT("Saved %s -> %s (Success=%d)"), *Package->GetName(), *Filename, bSaved ? 1 : 0);
	return bSaved;
}

UMaterial* UGenerateParitySceneCommandlet::CreateParityBaseMaterial(const TCHAR* PackagePath)
{
	FName AssetName;
	UPackage* Package = CreateCleanPackage(PackagePath, AssetName);
	UMaterial* Material = NewObject<UMaterial>(Package, AssetName, RF_Public | RF_Standalone);
	Material->BlendMode = BLEND_Opaque;
	Material->TwoSided = false;

	UMaterialEditorOnlyData* EditorData = Material->GetEditorOnlyData();

	UMaterialExpressionVectorParameter* BaseColorParam = NewObject<UMaterialExpressionVectorParameter>(Material);
	BaseColorParam->ParameterName = FName(TEXT("BaseColor"));
	BaseColorParam->DefaultValue = FLinearColor(0.82f, 0.80f, 0.76f, 1.0f);
	BaseColorParam->MaterialExpressionEditorX = -380;
	BaseColorParam->MaterialExpressionEditorY = -200;
	Material->GetExpressionCollection().AddExpression(BaseColorParam);
	EditorData->BaseColor.Connect(0, BaseColorParam);

	UMaterialExpressionScalarParameter* MetallicParam = NewObject<UMaterialExpressionScalarParameter>(Material);
	MetallicParam->ParameterName = FName(TEXT("Metallic"));
	MetallicParam->DefaultValue = 0.0f;
	MetallicParam->MaterialExpressionEditorX = -380;
	MetallicParam->MaterialExpressionEditorY = 0;
	Material->GetExpressionCollection().AddExpression(MetallicParam);
	EditorData->Metallic.Connect(0, MetallicParam);

	UMaterialExpressionScalarParameter* RoughnessParam = NewObject<UMaterialExpressionScalarParameter>(Material);
	RoughnessParam->ParameterName = FName(TEXT("Roughness"));
	RoughnessParam->DefaultValue = 0.65f;
	RoughnessParam->MaterialExpressionEditorX = -380;
	RoughnessParam->MaterialExpressionEditorY = 120;
	Material->GetExpressionCollection().AddExpression(RoughnessParam);
	EditorData->Roughness.Connect(0, RoughnessParam);

	UMaterialExpressionVectorParameter* EmissiveColorParam = NewObject<UMaterialExpressionVectorParameter>(Material);
	EmissiveColorParam->ParameterName = FName(TEXT("EmissiveColor"));
	EmissiveColorParam->DefaultValue = FLinearColor(0.0f, 0.0f, 0.0f, 1.0f);
	EmissiveColorParam->MaterialExpressionEditorX = -520;
	EmissiveColorParam->MaterialExpressionEditorY = 260;
	Material->GetExpressionCollection().AddExpression(EmissiveColorParam);

	UMaterialExpressionScalarParameter* EmissiveStrengthParam = NewObject<UMaterialExpressionScalarParameter>(Material);
	EmissiveStrengthParam->ParameterName = FName(TEXT("EmissiveStrength"));
	EmissiveStrengthParam->DefaultValue = 0.0f;
	EmissiveStrengthParam->MaterialExpressionEditorX = -520;
	EmissiveStrengthParam->MaterialExpressionEditorY = 440;
	Material->GetExpressionCollection().AddExpression(EmissiveStrengthParam);

	UMaterialExpressionMultiply* EmissiveMul = NewObject<UMaterialExpressionMultiply>(Material);
	EmissiveMul->A.Connect(0, EmissiveColorParam);
	EmissiveMul->B.Connect(0, EmissiveStrengthParam);
	EmissiveMul->MaterialExpressionEditorX = -240;
	EmissiveMul->MaterialExpressionEditorY = 320;
	Material->GetExpressionCollection().AddExpression(EmissiveMul);
	EditorData->EmissiveColor.Connect(0, EmissiveMul);

	Material->SetUsageByFlag(MATUSAGE_Nanite, true);
	Material->PreEditChange(nullptr);
	Material->PostEditChange();

	SaveAssetPackage(Package, Material, false);
	return Material;
}

UMaterial* UGenerateParitySceneCommandlet::CreateParityMaskedMaterial(const TCHAR* PackagePath)
{
	FName AssetName;
	UPackage* Package = CreateCleanPackage(PackagePath, AssetName);
	UMaterial* Material = NewObject<UMaterial>(Package, AssetName, RF_Public | RF_Standalone);
	Material->BlendMode = BLEND_Masked;
	Material->TwoSided = true;
	Material->OpacityMaskClipValue = 0.333f;

	UMaterialEditorOnlyData* EditorData = Material->GetEditorOnlyData();

	UMaterialExpressionVectorParameter* BaseColorParam = NewObject<UMaterialExpressionVectorParameter>(Material);
	BaseColorParam->ParameterName = FName(TEXT("BaseColor"));
	BaseColorParam->DefaultValue = FLinearColor(0.76f, 0.62f, 0.40f, 1.0f);
	BaseColorParam->MaterialExpressionEditorX = -380;
	BaseColorParam->MaterialExpressionEditorY = -200;
	Material->GetExpressionCollection().AddExpression(BaseColorParam);
	EditorData->BaseColor.Connect(0, BaseColorParam);

	UMaterialExpressionScalarParameter* MetallicParam = NewObject<UMaterialExpressionScalarParameter>(Material);
	MetallicParam->ParameterName = FName(TEXT("Metallic"));
	MetallicParam->DefaultValue = 0.30f;
	MetallicParam->MaterialExpressionEditorX = -380;
	MetallicParam->MaterialExpressionEditorY = 0;
	Material->GetExpressionCollection().AddExpression(MetallicParam);
	EditorData->Metallic.Connect(0, MetallicParam);

	UMaterialExpressionScalarParameter* RoughnessParam = NewObject<UMaterialExpressionScalarParameter>(Material);
	RoughnessParam->ParameterName = FName(TEXT("Roughness"));
	RoughnessParam->DefaultValue = 0.42f;
	RoughnessParam->MaterialExpressionEditorX = -380;
	RoughnessParam->MaterialExpressionEditorY = 120;
	Material->GetExpressionCollection().AddExpression(RoughnessParam);
	EditorData->Roughness.Connect(0, RoughnessParam);

	// Procedural architectural lattice opacity mask:
	// step(0.34, max(abs(frac(UV * 8).x - 0.5), abs(frac(UV * 8).y - 0.5)))
	// Solid bars near cell borders (>= 0.34), clean open square cutouts inside (< 0.34).
	UMaterialExpressionTextureCoordinate* TexCoord = NewObject<UMaterialExpressionTextureCoordinate>(Material);
	TexCoord->CoordinateIndex = 0;
	TexCoord->UTiling = 8.0f;
	TexCoord->VTiling = 8.0f;
	TexCoord->MaterialExpressionEditorX = -980;
	TexCoord->MaterialExpressionEditorY = 340;
	Material->GetExpressionCollection().AddExpression(TexCoord);

	UMaterialExpressionFrac* FracUV = NewObject<UMaterialExpressionFrac>(Material);
	FracUV->Input.Connect(0, TexCoord);
	FracUV->MaterialExpressionEditorX = -820;
	FracUV->MaterialExpressionEditorY = 340;
	Material->GetExpressionCollection().AddExpression(FracUV);

	UMaterialExpressionSubtract* SubHalf = NewObject<UMaterialExpressionSubtract>(Material);
	SubHalf->A.Connect(0, FracUV);
	SubHalf->ConstB = 0.5f;
	SubHalf->MaterialExpressionEditorX = -680;
	SubHalf->MaterialExpressionEditorY = 340;
	Material->GetExpressionCollection().AddExpression(SubHalf);

	UMaterialExpressionAbs* AbsUV = NewObject<UMaterialExpressionAbs>(Material);
	AbsUV->Input.Connect(0, SubHalf);
	AbsUV->MaterialExpressionEditorX = -540;
	AbsUV->MaterialExpressionEditorY = 340;
	Material->GetExpressionCollection().AddExpression(AbsUV);

	UMaterialExpressionComponentMask* MaskU = NewObject<UMaterialExpressionComponentMask>(Material);
	MaskU->Input.Connect(0, AbsUV);
	MaskU->R = 1;
	MaskU->G = 0;
	MaskU->B = 0;
	MaskU->A = 0;
	MaskU->MaterialExpressionEditorX = -400;
	MaskU->MaterialExpressionEditorY = 280;
	Material->GetExpressionCollection().AddExpression(MaskU);

	UMaterialExpressionComponentMask* MaskV = NewObject<UMaterialExpressionComponentMask>(Material);
	MaskV->Input.Connect(0, AbsUV);
	MaskV->R = 0;
	MaskV->G = 1;
	MaskV->B = 0;
	MaskV->A = 0;
	MaskV->MaterialExpressionEditorX = -400;
	MaskV->MaterialExpressionEditorY = 400;
	Material->GetExpressionCollection().AddExpression(MaskV);

	UMaterialExpressionMax* MaxUV = NewObject<UMaterialExpressionMax>(Material);
	MaxUV->A.Connect(0, MaskU);
	MaxUV->B.Connect(0, MaskV);
	MaxUV->MaterialExpressionEditorX = -250;
	MaxUV->MaterialExpressionEditorY = 340;
	Material->GetExpressionCollection().AddExpression(MaxUV);

	UMaterialExpressionStep* LatticeStep = NewObject<UMaterialExpressionStep>(Material);
	LatticeStep->ConstY = 0.34f;
	LatticeStep->X.Connect(0, MaxUV);
	LatticeStep->MaterialExpressionEditorX = -120;
	LatticeStep->MaterialExpressionEditorY = 340;
	Material->GetExpressionCollection().AddExpression(LatticeStep);

	EditorData->OpacityMask.Connect(0, LatticeStep);

	Material->SetUsageByFlag(MATUSAGE_Nanite, true);
	Material->PreEditChange(nullptr);
	Material->PostEditChange();

	SaveAssetPackage(Package, Material, false);
	return Material;
}

UMaterialInstanceConstant* UGenerateParitySceneCommandlet::CreateMaterialInstance(
	const TCHAR* PackagePath,
	UMaterialInterface* ParentMat,
	const FLinearColor& BaseColor,
	float Roughness,
	float Metallic,
	const FLinearColor& EmissiveColor,
	float EmissiveStrength)
{
	FName AssetName;
	UPackage* Package = CreateCleanPackage(PackagePath, AssetName);
	UMaterialInstanceConstant* MIC = NewObject<UMaterialInstanceConstant>(Package, AssetName, RF_Public | RF_Standalone);
	MIC->SetParentEditorOnly(ParentMat);
	MIC->SetVectorParameterValueEditorOnly(FMaterialParameterInfo(TEXT("BaseColor")), BaseColor);
	MIC->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("Roughness")), Roughness);
	MIC->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("Metallic")), Metallic);
	if (EmissiveStrength > 0.0f)
	{
		MIC->SetVectorParameterValueEditorOnly(FMaterialParameterInfo(TEXT("EmissiveColor")), EmissiveColor);
		MIC->SetScalarParameterValueEditorOnly(FMaterialParameterInfo(TEXT("EmissiveStrength")), EmissiveStrength);
	}
	MIC->PostEditChange();

	SaveAssetPackage(Package, MIC, false);
	return MIC;
}

UStaticMesh* UGenerateParitySceneCommandlet::CreateNaniteStaticMesh(
	const TCHAR* PackagePath,
	const FMeshDescription& MeshDesc,
	UMaterialInterface* DefaultMaterial)
{
	FName AssetName;
	UPackage* Package = CreateCleanPackage(PackagePath, AssetName);
	UStaticMesh* StaticMesh = NewObject<UStaticMesh>(Package, AssetName, RF_Public | RF_Standalone);

	StaticMesh->SetNumSourceModels(1);
	FMeshBuildSettings& BuildSettings = StaticMesh->GetSourceModel(0).BuildSettings;
	BuildSettings.bRecomputeNormals = false;
	BuildSettings.bRecomputeTangents = true;
	BuildSettings.bUseMikkTSpace = true;
	BuildSettings.bRemoveDegenerates = true;
	BuildSettings.bGenerateLightmapUVs = false;
	BuildSettings.bGenerateDistanceFieldAsIfTwoSided = false;
	BuildSettings.DistanceFieldResolutionScale = 1.0f;

	FMeshNaniteSettings& NaniteSettings = StaticMesh->GetNaniteSettings();
	NaniteSettings.bEnabled = true;

	StaticMesh->GetStaticMaterials().Reset();
	StaticMesh->GetStaticMaterials().Add(FStaticMaterial(DefaultMaterial, FName(TEXT("MaterialSlot0")), FName(TEXT("MaterialSlot0"))));

	UStaticMesh::FBuildMeshDescriptionsParams BuildParams;
	BuildParams.bMarkPackageDirty = true;
	BuildParams.bBuildSimpleCollision = false;
	BuildParams.bCommitMeshDescription = true;
	BuildParams.bFastBuild = false;

	const TArray<const FMeshDescription*> Descriptions = { &MeshDesc };
	StaticMesh->BuildFromMeshDescriptions(Descriptions, BuildParams);

	FAssetCompilingManager::Get().FinishAllCompilation();

	UE_LOG(LogParitySceneGen, Display, TEXT("Built Nanite StaticMesh %s: HasValidNaniteData=%d NumTris=%d"),
		PackagePath, StaticMesh->HasValidNaniteData() ? 1 : 0, MeshDesc.Triangles().Num());

	SaveAssetPackage(Package, StaticMesh, false);
	return StaticMesh;
}

int32 UGenerateParitySceneCommandlet::BuildNaniteSculptureMesh(FMeshDescription& OutMeshDesc)
{
	// 384 x 160 x 2 = 122,880 triangles watertight displaced twisted torus knot
	const int32 NumU = 384;
	const int32 NumV = 160;

	FProceduralMeshHelper Helper(OutMeshDesc);
	OutMeshDesc.ReserveNewVertices(NumU * NumV);
	OutMeshDesc.ReserveNewVertexInstances((NumU + 1) * (NumV + 1));
	OutMeshDesc.ReserveNewTriangles(NumU * NumV * 2);

	TArray<FVertexID> VertGrid;
	VertGrid.SetNum(NumU * NumV);
	TArray<FVector3f> PosGrid;
	PosGrid.SetNum(NumU * NumV);
	TArray<FVector3f> NormGrid;
	NormGrid.SetNum(NumU * NumV);

	const float EpsU = 1e-3f;
	const float EpsV = 1e-3f;

	for (int32 iu = 0; iu < NumU; ++iu)
	{
		const float U = (2.0f * UE_PI * static_cast<float>(iu)) / static_cast<float>(NumU);
		for (int32 iv = 0; iv < NumV; ++iv)
		{
			const float V = (2.0f * UE_PI * static_cast<float>(iv)) / static_cast<float>(NumV);
			const int32 Idx = iu * NumV + iv;

			FVector3f Center;
			const FVector3f P = EvalTorusKnotSurface(U, V, Center);
			FVector3f DummyC;
			const FVector3f dPdU = EvalTorusKnotSurface(U + EpsU, V, DummyC) - EvalTorusKnotSurface(U - EpsU, V, DummyC);
			const FVector3f dPdV = EvalTorusKnotSurface(U, V + EpsV, DummyC) - EvalTorusKnotSurface(U, V - EpsV, DummyC);

			FVector3f N = FVector3f::CrossProduct(dPdU, dPdV).GetSafeNormal();
			const FVector3f Radial = (P - Center).GetSafeNormal();
			if (FVector3f::DotProduct(N, Radial) < 0.0f)
			{
				N = -N;
			}
			if (N.IsNearlyZero())
			{
				N = Radial;
			}

			PosGrid[Idx] = P;
			NormGrid[Idx] = N;
			VertGrid[Idx] = Helper.AddVertex(P);
		}
	}

	// Separate VertexInstances along UV seam (iu == NumU or iv == NumV) sharing underlying FVertexID
	TArray<FVertexInstanceID> VIGrid;
	VIGrid.SetNum((NumU + 1) * (NumV + 1));
	for (int32 iu = 0; iu <= NumU; ++iu)
	{
		const int32 WrapU = iu % NumU;
		const float UF = static_cast<float>(iu) / static_cast<float>(NumU);
		for (int32 iv = 0; iv <= NumV; ++iv)
		{
			const int32 WrapV = iv % NumV;
			const float VF = static_cast<float>(iv) / static_cast<float>(NumV);
			const int32 BaseIdx = WrapU * NumV + WrapV;
			VIGrid[iu * (NumV + 1) + iv] = Helper.AddVertexInstance(VertGrid[BaseIdx], NormGrid[BaseIdx], FVector2f(UF * 6.0f, VF * 2.0f));
		}
	}

	for (int32 iu = 0; iu < NumU; ++iu)
	{
		const int32 U0 = iu % NumU;
		const int32 U1 = (iu + 1) % NumU;
		for (int32 iv = 0; iv < NumV; ++iv)
		{
			const int32 V0 = iv % NumV;
			const int32 V1 = (iv + 1) % NumV;

			const FVector3f& P00 = PosGrid[U0 * NumV + V0];
			const FVector3f& P10 = PosGrid[U1 * NumV + V0];
			const FVector3f& P11 = PosGrid[U1 * NumV + V1];
			const FVector3f& P01 = PosGrid[U0 * NumV + V1];

			const FVector3f HintA = (NormGrid[U0 * NumV + V0] + NormGrid[U1 * NumV + V0] + NormGrid[U1 * NumV + V1]).GetSafeNormal();
			const FVector3f HintB = (NormGrid[U0 * NumV + V0] + NormGrid[U1 * NumV + V1] + NormGrid[U0 * NumV + V1]).GetSafeNormal();

			const FVertexInstanceID VI00 = VIGrid[iu * (NumV + 1) + iv];
			const FVertexInstanceID VI10 = VIGrid[(iu + 1) * (NumV + 1) + iv];
			const FVertexInstanceID VI11 = VIGrid[(iu + 1) * (NumV + 1) + (iv + 1)];
			const FVertexInstanceID VI01 = VIGrid[iu * (NumV + 1) + (iv + 1)];

			Helper.AddOrientedTriangle(VI00, VI10, VI11, P00, P10, P11, HintA);
			Helper.AddOrientedTriangle(VI00, VI11, VI01, P00, P11, P01, HintB);
		}
	}

	return Helper.TriangleCount;
}

int32 UGenerateParitySceneCommandlet::BuildNaniteColumnMesh(FMeshDescription& OutMeshDesc)
{
	// 192 radial segments x 85 vertical bands x 2 + 2 end caps = 33,024 triangles
	const int32 NumTheta = 192;
	const int32 NumZ = 86;
	const float Height = 480.0f;

	FProceduralMeshHelper Helper(OutMeshDesc);
	OutMeshDesc.ReserveNewVertices(NumTheta * NumZ + 2);
	OutMeshDesc.ReserveNewVertexInstances((NumTheta + 1) * NumZ + NumTheta * 2 + 2);
	OutMeshDesc.ReserveNewTriangles(NumTheta * (NumZ - 1) * 2 + NumTheta * 2);

	TArray<FVertexID> VertGrid;
	VertGrid.SetNum(NumTheta * NumZ);
	TArray<FVector3f> PosGrid;
	PosGrid.SetNum(NumTheta * NumZ);
	TArray<FVector3f> NormGrid;
	NormGrid.SetNum(NumTheta * NumZ);

	const float EpsT = 1e-3f;
	const float EpsZ = 0.5f;

	for (int32 iz = 0; iz < NumZ; ++iz)
	{
		const float Z = (Height * static_cast<float>(iz)) / static_cast<float>(NumZ - 1);
		for (int32 it = 0; it < NumTheta; ++it)
		{
			const float Theta = (2.0f * UE_PI * static_cast<float>(it)) / static_cast<float>(NumTheta);
			const float R = EvalColumnRadius(Theta, Z);

			const FVector3f P(R * FMath::Cos(Theta), R * FMath::Sin(Theta), Z);

			const float Rtp = EvalColumnRadius(Theta + EpsT, Z);
			const float Rtm = EvalColumnRadius(Theta - EpsT, Z);
			const FVector3f dPdT = FVector3f(Rtp * FMath::Cos(Theta + EpsT), Rtp * FMath::Sin(Theta + EpsT), Z)
				- FVector3f(Rtm * FMath::Cos(Theta - EpsT), Rtm * FMath::Sin(Theta - EpsT), Z);

			const float Zp = FMath::Min(Height, Z + EpsZ);
			const float Zm = FMath::Max(0.0f, Z - EpsZ);
			const float Rzp = EvalColumnRadius(Theta, Zp);
			const float Rzm = EvalColumnRadius(Theta, Zm);
			const FVector3f dPdZ = FVector3f(Rzp * FMath::Cos(Theta), Rzp * FMath::Sin(Theta), Zp)
				- FVector3f(Rzm * FMath::Cos(Theta), Rzm * FMath::Sin(Theta), Zm);

			FVector3f N = FVector3f::CrossProduct(dPdT, dPdZ).GetSafeNormal();
			const FVector3f Outward(FMath::Cos(Theta), FMath::Sin(Theta), 0.0f);
			if (FVector3f::DotProduct(N, Outward) < 0.0f)
			{
				N = -N;
			}
			if (N.IsNearlyZero())
			{
				N = Outward;
			}

			const int32 Idx = iz * NumTheta + it;
			PosGrid[Idx] = P;
			NormGrid[Idx] = N;
			VertGrid[Idx] = Helper.AddVertex(P);
		}
	}

	TArray<FVertexInstanceID> VIGrid;
	VIGrid.SetNum(NumZ * (NumTheta + 1));
	for (int32 iz = 0; iz < NumZ; ++iz)
	{
		const float VF = static_cast<float>(iz) / static_cast<float>(NumZ - 1);
		for (int32 it = 0; it <= NumTheta; ++it)
		{
			const int32 WrapT = it % NumTheta;
			const float UF = static_cast<float>(it) / static_cast<float>(NumTheta);
			const int32 BaseIdx = iz * NumTheta + WrapT;
			VIGrid[iz * (NumTheta + 1) + it] = Helper.AddVertexInstance(VertGrid[BaseIdx], NormGrid[BaseIdx], FVector2f(UF * 2.0f, VF * 4.0f));
		}
	}

	for (int32 iz = 0; iz < NumZ - 1; ++iz)
	{
		for (int32 it = 0; it < NumTheta; ++it)
		{
			const int32 T0 = it % NumTheta;
			const int32 T1 = (it + 1) % NumTheta;

			const FVector3f& P00 = PosGrid[iz * NumTheta + T0];
			const FVector3f& P01 = PosGrid[iz * NumTheta + T1];
			const FVector3f& P11 = PosGrid[(iz + 1) * NumTheta + T1];
			const FVector3f& P10 = PosGrid[(iz + 1) * NumTheta + T0];

			const FVector3f Hint = (NormGrid[iz * NumTheta + T0] + NormGrid[iz * NumTheta + T1] + NormGrid[(iz + 1) * NumTheta + T0]).GetSafeNormal();

			const FVertexInstanceID VI00 = VIGrid[iz * (NumTheta + 1) + it];
			const FVertexInstanceID VI01 = VIGrid[iz * (NumTheta + 1) + (it + 1)];
			const FVertexInstanceID VI11 = VIGrid[(iz + 1) * (NumTheta + 1) + (it + 1)];
			const FVertexInstanceID VI10 = VIGrid[(iz + 1) * (NumTheta + 1) + it];

			Helper.AddOrientedTriangle(VI00, VI01, VI11, P00, P01, P11, Hint);
			Helper.AddOrientedTriangle(VI00, VI11, VI10, P00, P11, P10, Hint);
		}
	}

	// Bottom cap (Z = 0, normal -Z) & Top cap (Z = Height, normal +Z) for closed watertight Distance Field
	const FVector3f BotCenterPos(0.0f, 0.0f, 0.0f);
	const FVertexID BotCenterV = Helper.AddVertex(BotCenterPos);
	const FVertexInstanceID BotCenterVI = Helper.AddVertexInstance(BotCenterV, FVector3f(0.0f, 0.0f, -1.0f), FVector2f(0.5f, 0.5f));

	const FVector3f TopCenterPos(0.0f, 0.0f, Height);
	const FVertexID TopCenterV = Helper.AddVertex(TopCenterPos);
	const FVertexInstanceID TopCenterVI = Helper.AddVertexInstance(TopCenterV, FVector3f(0.0f, 0.0f, 1.0f), FVector2f(0.5f, 0.5f));

	TArray<FVertexInstanceID> BotRingVI;
	TArray<FVertexInstanceID> TopRingVI;
	BotRingVI.SetNum(NumTheta);
	TopRingVI.SetNum(NumTheta);

	for (int32 it = 0; it < NumTheta; ++it)
	{
		const float Theta = (2.0f * UE_PI * static_cast<float>(it)) / static_cast<float>(NumTheta);
		const FVector2f CapUV(0.5f + 0.5f * FMath::Cos(Theta), 0.5f + 0.5f * FMath::Sin(Theta));
		BotRingVI[it] = Helper.AddVertexInstance(VertGrid[it], FVector3f(0.0f, 0.0f, -1.0f), CapUV);
		TopRingVI[it] = Helper.AddVertexInstance(VertGrid[(NumZ - 1) * NumTheta + it], FVector3f(0.0f, 0.0f, 1.0f), CapUV);
	}

	for (int32 it = 0; it < NumTheta; ++it)
	{
		const int32 Next = (it + 1) % NumTheta;
		Helper.AddOrientedTriangle(
			BotCenterVI, BotRingVI[Next], BotRingVI[it],
			BotCenterPos, PosGrid[Next], PosGrid[it],
			FVector3f(0.0f, 0.0f, -1.0f));

		const int32 TopBase = (NumZ - 1) * NumTheta;
		Helper.AddOrientedTriangle(
			TopCenterVI, TopRingVI[it], TopRingVI[Next],
			TopCenterPos, PosGrid[TopBase + it], PosGrid[TopBase + Next],
			FVector3f(0.0f, 0.0f, 1.0f));
	}

	return Helper.TriangleCount;
}

int32 UGenerateParitySceneCommandlet::BuildNaniteWallMesh(FMeshDescription& OutMeshDesc)
{
	// Centered 400 x 32 x 400 cm beveled architectural panel with 3x3 recessed coffers
	// 44x44 front + 44x44 back + 4 rim edges = 8,096 watertight triangles
	const int32 GridN = 44;
	const float HalfW = 200.0f;
	const float HalfH = 200.0f;
	const float HalfT = 16.0f;
	const int32 Stride = GridN + 1;

	FProceduralMeshHelper Helper(OutMeshDesc);
	OutMeshDesc.ReserveNewVertices(Stride * Stride * 2);
	OutMeshDesc.ReserveNewVertexInstances(Stride * Stride * 2 + Stride * 8);
	OutMeshDesc.ReserveNewTriangles(GridN * GridN * 4 + GridN * 8);

	TArray<FVertexID> FrontV, BackV;
	TArray<FVector3f> FrontP, BackP;
	TArray<FVertexInstanceID> FrontVI, BackVI;
	FrontV.SetNum(Stride * Stride);
	BackV.SetNum(Stride * Stride);
	FrontP.SetNum(Stride * Stride);
	BackP.SetNum(Stride * Stride);
	FrontVI.SetNum(Stride * Stride);
	BackVI.SetNum(Stride * Stride);

	const float EpsUV = 1.0f / static_cast<float>(GridN * 2);

	for (int32 iz = 0; iz <= GridN; ++iz)
	{
		const float V = static_cast<float>(iz) / static_cast<float>(GridN);
		const float Z = FMath::Lerp(-HalfH, HalfH, V);
		for (int32 ix = 0; ix <= GridN; ++ix)
		{
			const float U = static_cast<float>(ix) / static_cast<float>(GridN);
			const float X = FMath::Lerp(-HalfW, HalfW, U);
			const int32 Idx = iz * Stride + ix;

			const float Relief = EvalWallCofferRelief(U, V);
			const float dRdU = (EvalWallCofferRelief(FMath::Min(1.0f, U + EpsUV), V) - EvalWallCofferRelief(FMath::Max(0.0f, U - EpsUV), V)) / (2.0f * EpsUV * (2.0f * HalfW));
			const float dRdV = (EvalWallCofferRelief(U, FMath::Min(1.0f, V + EpsUV)) - EvalWallCofferRelief(U, FMath::Max(0.0f, V - EpsUV))) / (2.0f * EpsUV * (2.0f * HalfH));

			// Front face at +Y (recessed inward in -Y)
			const FVector3f PF(X, HalfT - Relief, Z);
			const FVector3f NF = FVector3f(dRdU, 1.0f, dRdV).GetSafeNormal();
			FrontP[Idx] = PF;
			FrontV[Idx] = Helper.AddVertex(PF);
			FrontVI[Idx] = Helper.AddVertexInstance(FrontV[Idx], NF, FVector2f(U, V));

			// Back face at -Y (recessed inward in +Y)
			const FVector3f PB(X, -HalfT + Relief, Z);
			const FVector3f NB = FVector3f(dRdU, -1.0f, dRdV).GetSafeNormal();
			BackP[Idx] = PB;
			BackV[Idx] = Helper.AddVertex(PB);
			BackVI[Idx] = Helper.AddVertexInstance(BackV[Idx], NB, FVector2f(U, V));
		}
	}

	// Front & back face quads
	for (int32 iz = 0; iz < GridN; ++iz)
	{
		for (int32 ix = 0; ix < GridN; ++ix)
		{
			const int32 I00 = iz * Stride + ix;
			const int32 I10 = iz * Stride + (ix + 1);
			const int32 I11 = (iz + 1) * Stride + (ix + 1);
			const int32 I01 = (iz + 1) * Stride + ix;

			Helper.AddOrientedTriangle(FrontVI[I00], FrontVI[I10], FrontVI[I11], FrontP[I00], FrontP[I10], FrontP[I11], FVector3f(0.0f, 1.0f, 0.0f));
			Helper.AddOrientedTriangle(FrontVI[I00], FrontVI[I11], FrontVI[I01], FrontP[I00], FrontP[I11], FrontP[I01], FVector3f(0.0f, 1.0f, 0.0f));

			Helper.AddOrientedTriangle(BackVI[I00], BackVI[I11], BackVI[I10], BackP[I00], BackP[I11], BackP[I10], FVector3f(0.0f, -1.0f, 0.0f));
			Helper.AddOrientedTriangle(BackVI[I00], BackVI[I01], BackVI[I11], BackP[I00], BackP[I01], BackP[I11], FVector3f(0.0f, -1.0f, 0.0f));
		}
	}

	// 4 perimeter rim strips sharing border FVertexIDs for watertight manifold
	auto AddRimStrip = [&](const TArray<int32>& BorderIndices, const FVector3f& RimNormal)
	{
		TArray<FVertexInstanceID> RimFVI, RimBVI;
		RimFVI.SetNum(BorderIndices.Num());
		RimBVI.SetNum(BorderIndices.Num());
		for (int32 k = 0; k < BorderIndices.Num(); ++k)
		{
			const float T = static_cast<float>(k) / static_cast<float>(BorderIndices.Num() - 1);
			const int32 Idx = BorderIndices[k];
			RimFVI[k] = Helper.AddVertexInstance(FrontV[Idx], RimNormal, FVector2f(T, 0.0f));
			RimBVI[k] = Helper.AddVertexInstance(BackV[Idx], RimNormal, FVector2f(T, 1.0f));
		}
		for (int32 k = 0; k < BorderIndices.Num() - 1; ++k)
		{
			const int32 Idx0 = BorderIndices[k];
			const int32 Idx1 = BorderIndices[k + 1];
			Helper.AddOrientedTriangle(RimFVI[k], RimFVI[k + 1], RimBVI[k + 1], FrontP[Idx0], FrontP[Idx1], BackP[Idx1], RimNormal);
			Helper.AddOrientedTriangle(RimFVI[k], RimBVI[k + 1], RimBVI[k], FrontP[Idx0], BackP[Idx1], BackP[Idx0], RimNormal);
		}
	};

	TArray<int32> BottomBorder, TopBorder, LeftBorder, RightBorder;
	BottomBorder.Reserve(Stride);
	TopBorder.Reserve(Stride);
	LeftBorder.Reserve(Stride);
	RightBorder.Reserve(Stride);
	for (int32 i = 0; i <= GridN; ++i)
	{
		BottomBorder.Add(i);
		TopBorder.Add(GridN * Stride + i);
		LeftBorder.Add(i * Stride);
		RightBorder.Add(i * Stride + GridN);
	}
	AddRimStrip(BottomBorder, FVector3f(0.0f, 0.0f, -1.0f));
	AddRimStrip(TopBorder, FVector3f(0.0f, 0.0f, 1.0f));
	AddRimStrip(LeftBorder, FVector3f(-1.0f, 0.0f, 0.0f));
	AddRimStrip(RightBorder, FVector3f(1.0f, 0.0f, 0.0f));

	return Helper.TriangleCount;
}

int32 UGenerateParitySceneCommandlet::Main(const FString& Params)
{
	UE_LOG(LogParitySceneGen, Display, TEXT("=== GenerateParitySceneCommandlet: Building UE 5.9 Nanite + Lumen + VSM Benchmark Assets ==="));

	// 1. Materials (opaque PBR + procedural masked lattice for Nanite programmable raster)
	UMaterial* BaseMat = CreateParityBaseMaterial(TEXT("/Game/Materials/M_ParityBase"));
	UMaterial* MaskedMat = CreateParityMaskedMaterial(TEXT("/Game/Materials/M_ParityMasked"));
	if (!BaseMat || !MaskedMat)
	{
		UE_LOG(LogParitySceneGen, Error, TEXT("Failed to create base/masked materials."));
		return 1;
	}

	UMaterialInstanceConstant* RedMat = CreateMaterialInstance(
		TEXT("/Game/Materials/MI_ParityRed"), BaseMat, FLinearColor(0.85f, 0.06f, 0.05f, 1.0f), 0.85f, 0.0f);
	UMaterialInstanceConstant* BlueMat = CreateMaterialInstance(
		TEXT("/Game/Materials/MI_ParityBlue"), BaseMat, FLinearColor(0.06f, 0.16f, 0.88f, 1.0f), 0.85f, 0.0f);
	UMaterialInstanceConstant* StoneMat = CreateMaterialInstance(
		TEXT("/Game/Materials/MI_ParityStone"), BaseMat, FLinearColor(0.72f, 0.69f, 0.63f, 1.0f), 0.82f, 0.0f);
	UMaterialInstanceConstant* AlabasterMat = CreateMaterialInstance(
		TEXT("/Game/Materials/MI_ParityAlabaster"), BaseMat, FLinearColor(0.90f, 0.89f, 0.87f, 1.0f), 0.72f, 0.0f);
	UMaterialInstanceConstant* ChromeMat = CreateMaterialInstance(
		TEXT("/Game/Materials/MI_ParityChrome"), BaseMat, FLinearColor(0.96f, 0.96f, 0.98f, 1.0f), 0.05f, 1.0f);
	UMaterialInstanceConstant* EmissiveMat = CreateMaterialInstance(
		TEXT("/Game/Materials/MI_ParityEmissive"), BaseMat,
		FLinearColor(0.15f, 0.92f, 1.0f, 1.0f), 0.25f, 0.0f,
		FLinearColor(0.15f, 0.92f, 1.0f, 1.0f), 12.0f);
	UMaterialInstanceConstant* LatticeMat = CreateMaterialInstance(
		TEXT("/Game/Materials/MI_ParityLattice"), MaskedMat, FLinearColor(0.76f, 0.62f, 0.40f, 1.0f), 0.42f, 0.35f);

	// 2. Real high-poly Nanite StaticMeshes
	FMeshDescription SculptureDesc;
	const int32 SculptureTris = BuildNaniteSculptureMesh(SculptureDesc);
	UStaticMesh* SculptureMesh = CreateNaniteStaticMesh(TEXT("/Game/Meshes/SM_NaniteSculpture"), SculptureDesc, AlabasterMat);

	FMeshDescription ColumnDesc;
	const int32 ColumnTris = BuildNaniteColumnMesh(ColumnDesc);
	UStaticMesh* ColumnMesh = CreateNaniteStaticMesh(TEXT("/Game/Meshes/SM_NaniteColumn"), ColumnDesc, AlabasterMat);

	FMeshDescription WallDesc;
	const int32 WallTris = BuildNaniteWallMesh(WallDesc);
	UStaticMesh* WallMesh = CreateNaniteStaticMesh(TEXT("/Game/Meshes/SM_NaniteWall"), WallDesc, StoneMat);

	UStaticMesh* BasicSphereMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));

	UE_LOG(LogParitySceneGen, Display, TEXT("Mesh triangle counts: SM_NaniteSculpture=%d, SM_NaniteColumn=%d, SM_NaniteWall=%d"),
		SculptureTris, ColumnTris, WallTris);

	// 3. Create /Game/Maps/NaniteLumenBench.umap
	FName WorldAssetName;
	UPackage* MapPackage = CreateCleanPackage(TEXT("/Game/Maps/NaniteLumenBench"), WorldAssetName);

	UWorld::InitializationValues InitValues = UWorld::InitializationValues()
		.ShouldSimulatePhysics(false)
		.EnableTraceCollision(true)
		.CreateNavigation(false)
		.CreateAISystem(false)
		.CreateWorldPartition(false);

	UWorld* World = UWorld::CreateWorld(
		EWorldType::Editor,
		/*bInformEngineOfWorld=*/false,
		WorldAssetName,
		MapPackage,
		/*bAddToRoot=*/false,
		ERHIFeatureLevel::Num,
		&InitValues);

	if (!World)
	{
		UE_LOG(LogParitySceneGen, Error, TEXT("Failed to create UWorld /Game/Maps/NaniteLumenBench."));
		return 1;
	}

	World->SetFlags(RF_Public | RF_Standalone);
	if (AWorldSettings* WS = World->GetWorldSettings())
	{
		WS->DefaultGameMode = AMobileParityBenchGameMode::StaticClass();
	}

	int64 TotalNaniteSceneTris = 0;

	auto PlaceMesh = [&](const TCHAR* Label, UStaticMesh* Mesh, UMaterialInterface* Mat, const FVector& Loc, const FRotator& Rot, const FVector& Scale, int32 TriCountIfNanite)
	{
		FActorSpawnParameters SpawnParams;
		SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AStaticMeshActor* Actor = World->SpawnActor<AStaticMeshActor>(AStaticMeshActor::StaticClass(), Loc, Rot, SpawnParams);
		if (Actor)
		{
			Actor->SetActorLabel(Label);
			UStaticMeshComponent* SMC = Actor->GetStaticMeshComponent();
			SMC->SetMobility(EComponentMobility::Static);
			SMC->SetStaticMesh(Mesh);
			if (Mat)
			{
				SMC->SetMaterial(0, Mat);
			}
			SMC->SetCastShadow(true);
			Actor->SetActorScale3D(Scale);
			TotalNaniteSceneTris += TriCountIfNanite;
		}
		return Actor;
	};

	// --- Cornell-Atrium Floor (3x3 coffered Nanite tiles spanning X/Y in [-600, +600], top surface at Z = 0) ---
	const float TileCoords[3] = { -400.0f, 0.0f, 400.0f };
	for (int32 ix = 0; ix < 3; ++ix)
	{
		for (int32 iy = 0; iy < 3; ++iy)
		{
			const FString Label = FString::Printf(TEXT("Floor_%d_%d"), ix, iy);
			PlaceMesh(*Label, WallMesh, StoneMat, FVector(TileCoords[ix], TileCoords[iy], -16.0f), FRotator(0.0f, 0.0f, 90.0f), FVector(1.0f, 1.0f, 1.0f), WallTris);
		}
	}

	// --- Left Wall (Vibrant Crimson RED at Y = -600, catches direct sunlight -> bounces intense red Lumen GI!) ---
	for (int32 i = 0; i < 3; ++i)
	{
		const FString Label = FString::Printf(TEXT("RedWall_%d"), i);
		PlaceMesh(*Label, WallMesh, RedMat, FVector(TileCoords[i], -600.0f, 280.0f), FRotator(0.0f, 0.0f, 0.0f), FVector(1.0f, 1.0f, 1.4f), WallTris);
	}

	// --- Right Wall (Vibrant Cobalt BLUE at Y = +600 -> cool blue indirect Lumen GI!) ---
	for (int32 i = 0; i < 3; ++i)
	{
		const FString Label = FString::Printf(TEXT("BlueWall_%d"), i);
		PlaceMesh(*Label, WallMesh, BlueMat, FVector(TileCoords[i], 600.0f, 280.0f), FRotator(0.0f, 180.0f, 0.0f), FVector(1.0f, 1.0f, 1.4f), WallTris);
	}

	// --- Back Wall (Neutral Warm Stone at X = +600, shaded alcove shows pure Lumen GI color bleeding!) ---
	for (int32 i = 0; i < 3; ++i)
	{
		const FString Label = FString::Printf(TEXT("BackWall_%d"), i);
		PlaceMesh(*Label, WallMesh, StoneMat, FVector(600.0f, TileCoords[i], 280.0f), FRotator(0.0f, 90.0f, 0.0f), FVector(1.0f, 1.0f, 1.4f), WallTris);
	}

	// --- Partial Skylight Roof (Back overhang X in [+200,+600] + Left/Right cornices; open sun-slot in center!) ---
	for (int32 i = 0; i < 3; ++i)
	{
		const FString Label = FString::Printf(TEXT("RoofBack_%d"), i);
		PlaceMesh(*Label, WallMesh, StoneMat, FVector(400.0f, TileCoords[i], 560.0f), FRotator(0.0f, 0.0f, 90.0f), FVector(1.0f, 1.0f, 1.0f), WallTris);
	}
	PlaceMesh(TEXT("RoofCornice_Left"), WallMesh, StoneMat, FVector(-200.0f, -510.0f, 560.0f), FRotator(0.0f, 0.0f, 90.0f), FVector(2.0f, 1.0f, 0.5f), WallTris);
	PlaceMesh(TEXT("RoofCornice_Right"), WallMesh, StoneMat, FVector(-200.0f, 510.0f, 560.0f), FRotator(0.0f, 0.0f, 90.0f), FVector(2.0f, 1.0f, 0.5f), WallTris);

	// --- Center Hero Nanite Sculpture on Stone Plinth (Alabaster -> crisp Nanite micro-triangles + red/blue GI bounce) ---
	PlaceMesh(TEXT("CenterPlinth"), WallMesh, StoneMat, FVector(0.0f, 0.0f, 14.0f), FRotator(0.0f, 0.0f, 90.0f), FVector(0.48f, 0.9f, 0.48f), WallTris);
	PlaceMesh(TEXT("HeroSculpture_Center"), SculptureMesh, AlabasterMat, FVector(0.0f, 0.0f, 148.0f), FRotator(0.0f, 15.0f, 0.0f), FVector(1.15f, 1.15f, 1.15f), SculptureTris);

	// --- 2x Extra Flanking Nanite Sculptures inside the Shaded Alcove ---
	PlaceMesh(TEXT("Sculpture_AlcoveLeft"), SculptureMesh, AlabasterMat, FVector(290.0f, -265.0f, 120.0f), FRotator(0.0f, 45.0f, 0.0f), FVector(0.85f, 0.85f, 0.85f), SculptureTris);
	PlaceMesh(TEXT("Sculpture_AlcoveRight"), SculptureMesh, AlabasterMat, FVector(290.0f, 265.0f, 120.0f), FRotator(0.0f, -45.0f, 0.0f), FVector(0.85f, 0.85f, 0.85f), SculptureTris);

	// --- 8x Fluted Classical Nanite Colonnade Pillars ---
	const float ColX[4] = { -320.0f, -80.0f, 160.0f, 400.0f };
	for (int32 i = 0; i < 4; ++i)
	{
		const FString LabelL = FString::Printf(TEXT("Column_Left_%d"), i);
		const FString LabelR = FString::Printf(TEXT("Column_Right_%d"), i);
		PlaceMesh(*LabelL, ColumnMesh, AlabasterMat, FVector(ColX[i], -430.0f, 0.0f), FRotator::ZeroRotator, FVector(1.0f, 1.0f, 1.13f), ColumnTris);
		PlaceMesh(*LabelR, ColumnMesh, AlabasterMat, FVector(ColX[i], 430.0f, 0.0f), FRotator::ZeroRotator, FVector(1.0f, 1.0f, 1.13f), ColumnTris);
	}

	// --- Glossy Metallic Sphere (Non-Nanite BasicShapes/Sphere -> Lumen Reflections + mixed Nanite/Non-Nanite HZB depth!) ---
	if (BasicSphereMesh)
	{
		PlaceMesh(TEXT("GlossyReflectionSphere_NonNanite"), BasicSphereMesh, ChromeMat, FVector(-140.0f, 215.0f, 70.0f), FRotator::ZeroRotator, FVector(1.4f, 1.4f, 1.4f), 0);
	}

	// --- Bright Cyan Emissive Panel (EmissiveStrength=12.0 -> Lumen Surface Cache Emissive Indirect Lighting!) ---
	PlaceMesh(TEXT("LumenEmissivePanel"), WallMesh, EmissiveMat, FVector(190.0f, 495.0f, 190.0f), FRotator(0.0f, 180.0f, 0.0f), FVector(0.55f, 0.45f, 0.65f), WallTris);

	// --- Masked Nanite Lattice Panel (M_ParityMasked in direct sunbeam -> Nanite Masked Programmable Raster + VSM Masked Shadows!) ---
	PlaceMesh(TEXT("NaniteMaskedLatticePanel"), WallMesh, LatticeMat, FVector(-115.0f, -245.0f, 165.0f), FRotator(0.0f, 28.0f, 0.0f), FVector(0.65f, 0.35f, 0.82f), WallTris);

	// --- Lighting: Movable Sun DirectionalLight (casts VSM shadows through skylight onto red wall & hero sculpture) ---
	{
		FActorSpawnParameters SpawnParams;
		ADirectionalLight* SunActor = World->SpawnActor<ADirectionalLight>(ADirectionalLight::StaticClass(), FVector(0.0f, 0.0f, 800.0f), FRotator(-48.0f, -55.0f, 0.0f), SpawnParams);
		if (SunActor)
		{
			SunActor->SetActorLabel(TEXT("SunDirectionalLight"));
			if (UDirectionalLightComponent* DLC = SunActor->GetComponent())
			{
				DLC->SetMobility(EComponentMobility::Movable);
				DLC->SetIntensity(6.0f);
				DLC->SetLightColor(FLinearColor(1.0f, 0.95f, 0.86f));
				DLC->SetAtmosphereSunLight(true);
				DLC->CastShadows = true;
			}
		}
	}

	// --- Lighting: Movable Real-Time Capture SkyLight + SkyAtmosphere ---
	{
		FActorSpawnParameters SpawnParams;
		ASkyLight* SkyActor = World->SpawnActor<ASkyLight>(ASkyLight::StaticClass(), FVector(0.0f, 0.0f, 700.0f), FRotator::ZeroRotator, SpawnParams);
		if (SkyActor)
		{
			SkyActor->SetActorLabel(TEXT("RealTimeSkyLight"));
			if (USkyLightComponent* SLC = SkyActor->GetLightComponent())
			{
				SLC->SetMobility(EComponentMobility::Movable);
				SLC->SetRealTimeCapture(true);
				SLC->SetIntensity(1.0f);
				SLC->CastShadows = true;
			}
		}

		ASkyAtmosphere* AtmoActor = World->SpawnActor<ASkyAtmosphere>(ASkyAtmosphere::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
		if (AtmoActor)
		{
			AtmoActor->SetActorLabel(TEXT("SkyAtmosphere"));
		}
	}

	// --- PostProcessVolume: Unbound Lumen GI + Lumen Reflections + Locked Deterministic Exposure & Zero Motion Blur ---
	{
		FActorSpawnParameters SpawnParams;
		APostProcessVolume* PPV = World->SpawnActor<APostProcessVolume>(APostProcessVolume::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
		if (PPV)
		{
			PPV->SetActorLabel(TEXT("LumenParityPostProcess"));
			PPV->bEnabled = true;
			PPV->bUnbound = true;
			PPV->Priority = 10.0f;

			PPV->Settings.bOverride_DynamicGlobalIlluminationMethod = true;
			PPV->Settings.DynamicGlobalIlluminationMethod = EDynamicGlobalIlluminationMethod::Lumen;

			PPV->Settings.bOverride_ReflectionMethod = true;
			PPV->Settings.ReflectionMethod = EReflectionMethod::Lumen;

			PPV->Settings.bOverride_AutoExposureMethod = true;
			PPV->Settings.AutoExposureMethod = EAutoExposureMethod::AEM_Histogram;

			PPV->Settings.bOverride_AutoExposureBias = true;
			PPV->Settings.AutoExposureBias = 0.0f;

			PPV->Settings.bOverride_AutoExposureMinBrightness = true;
			PPV->Settings.AutoExposureMinBrightness = 1.0f;

			PPV->Settings.bOverride_AutoExposureMaxBrightness = true;
			PPV->Settings.AutoExposureMaxBrightness = 1.0f;

			PPV->Settings.bOverride_MotionBlurAmount = true;
			PPV->Settings.MotionBlurAmount = 0.0f;
		}
	}

	// --- Place AMobileParityBenchActor at origin (GameMode sets ViewTarget to it cleanly) ---
	{
		FActorSpawnParameters SpawnParams;
		AMobileParityBenchActor* BenchActor = World->SpawnActor<AMobileParityBenchActor>(AMobileParityBenchActor::StaticClass(), FVector::ZeroVector, FRotator::ZeroRotator, SpawnParams);
		if (BenchActor)
		{
			BenchActor->SetActorLabel(TEXT("MobileParityBenchActor"));
		}
	}

	FAssetCompilingManager::Get().FinishAllCompilation();

	const bool bSavedMap = SaveAssetPackage(MapPackage, World, /*bIsMap=*/true);
	World->DestroyWorld(false);

	UE_LOG(LogParitySceneGen, Display, TEXT("=== GenerateParitySceneCommandlet DONE: SavedMap=%d TotalNaniteTriangles=%lld ==="),
		bSavedMap ? 1 : 0, TotalNaniteSceneTris);

	return bSavedMap ? 0 : 1;
}
