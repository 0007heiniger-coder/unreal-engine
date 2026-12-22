// Copyright Epic Games, Inc. All Rights Reserved.
// Use of this file is governed by the Unreal Engine End User License Agreement in LICENSE.txt (https://www.unrealengine.com/eula), unless a custom license from Epic governs your use.

/*=============================================================================
	PoseableMeshComponent.cpp: UPoseableMeshComponent methods.
=============================================================================*/

#include "Components/PoseableMeshComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Animation/AnimStats.h"
#include "Animation/AnimInstance.h"
#include "Engine/SkinnedAsset.h"
#include "UObject/Stack.h"

#include UE_INLINE_GENERATED_CPP_BY_NAME(PoseableMeshComponent)

UPoseableMeshComponent::UPoseableMeshComponent(const FObjectInitializer& ObjectInitializer)
	: Super(ObjectInitializer)
	, bNeedsRefreshTransform (false)
{

}

bool UPoseableMeshComponent::AllocateTransformData()
{
	// Allocate transforms if not present.
	if ( Super::AllocateTransformData() )
	{
		if(BoneSpaceTransforms.Num() != GetSkinnedAsset()->GetRefSkeleton().GetNum() )
		{
			BoneSpaceTransforms = GetSkinnedAsset()->GetRefSkeleton().GetRefBonePose();

			TArray<FBoneIndexType> RequiredBoneIndexArray;
			RequiredBoneIndexArray.AddUninitialized(BoneSpaceTransforms.Num());
			for(int32 BoneIndex = 0; BoneIndex < BoneSpaceTransforms.Num(); ++BoneIndex)
			{
				RequiredBoneIndexArray[BoneIndex] = BoneIndex;
			}

			RequiredBones.InitializeTo(RequiredBoneIndexArray, UE::Anim::FCurveFilterSettings(UE::Anim::ECurveFilterMode::DisallowAll), *GetSkinnedAsset());
		}

		FillComponentSpaceTransforms();
		FinalizeBoneTransform();

		return true;
	}

	BoneSpaceTransforms.Empty();

	return false;
}

void UPoseableMeshComponent::RefreshBoneTransforms(FActorComponentTickFunction* TickFunction)
{
	SCOPE_CYCLE_COUNTER(STAT_RefreshBoneTransforms);

	// Can't do anything without a SkinnedAsset
	if( !GetSkinnedAsset())
	{
		return;
	}

	// Do nothing more if no bones in skeleton.
	if( GetNumComponentSpaceTransforms() == 0 )
	{
		return;
	}

	// We need the mesh space bone transforms now for renderer to get delta from ref pose:
	FillComponentSpaceTransforms();
	FinalizeBoneTransform();

	if (GetAttachChildren().Num() > 0)
	{
		UpdateChildTransforms();
	}
	const FBoxSphereBounds PreviousBounds = Bounds;
	UpdateBounds();
	if (SceneProxy == nullptr || IsRenderTransformDirty() ||
		!PreviousBounds.Origin.Equals(Bounds.Origin, 0.25) ||
		!PreviousBounds.BoxExtent.Equals(Bounds.BoxExtent, 0.25) ||
		FMath::Abs(PreviousBounds.SphereRadius - Bounds.SphereRadius) > 0.25)
	{
		MarkRenderTransformDirty();
	}
	MarkRenderDynamicDataDirty();

	bNeedsRefreshTransform = false;
}

void UPoseableMeshComponent::FillComponentSpaceTransforms()
{
	ANIM_MT_SCOPE_CYCLE_COUNTER(FillComponentSpaceTransforms, IsRunningParallelEvaluation());

	const USkinnedAsset* SkinnedAssetPtr = GetSkinnedAsset();
	if (!SkinnedAssetPtr)
	{
		return;
	}

	const FReferenceSkeleton& RefSkeleton = SkinnedAssetPtr->GetRefSkeleton();
	const int32 RefNumBones = RefSkeleton.GetNum();

	// If skeleton has changed then attempt to reallocate internal transform data
	if (BoneSpaceTransforms.Num() != RefNumBones)
	{
		verify(AllocateTransformData());
	}

	// right now all this does is to convert to SpaceBases
	check( RefNumBones == BoneSpaceTransforms.Num() );
	check( RefNumBones == GetNumComponentSpaceTransforms());
	check( RefNumBones == GetBoneVisibilityStates().Num() );

	const int32 NumBones = BoneSpaceTransforms.Num();

#if DO_GUARD_SLOW
	/** Keep track of which bones have been processed for fast look up */
	TArray<uint8, TInlineAllocator<256>> BoneProcessed;
	BoneProcessed.AddZeroed(NumBones);
#endif
	// Build in 3 passes.
	const FTransform* RESTRICT LocalTransformsData = BoneSpaceTransforms.GetData();
	FTransform* RESTRICT SpaceBasesData = GetEditableComponentSpaceTransforms().GetData();
	const FMeshBoneInfo* RESTRICT RefBoneInfoData = RefSkeleton.GetRefBoneInfo().GetData();
	
	SpaceBasesData[0] = LocalTransformsData[0];
#if DO_GUARD_SLOW
	BoneProcessed[0] = 1;
#endif

	const bool bRootIsIdentity = SpaceBasesData[0].Equals(FTransform::Identity, 0.0f);

	for (int32 BoneIndex = 1; BoneIndex < NumBones; BoneIndex++)
	{
		FPlatformMisc::Prefetch(SpaceBasesData + BoneIndex);

#if DO_GUARD_SLOW
		// Mark bone as processed
		BoneProcessed[BoneIndex] = 1;
#endif
		// For all bones below the root, final component-space transform is relative transform * component-space transform of parent.
		const int32 ParentIndex = RefBoneInfoData[BoneIndex].ParentIndex;

#if DO_GUARD_SLOW
		// Check the precondition that Parents occur before Children in the RequiredBones array.
		checkSlow(BoneProcessed[ParentIndex] == 1);
#endif
		if (ParentIndex == 0 && bRootIsIdentity)
		{
			SpaceBasesData[BoneIndex] = LocalTransformsData[BoneIndex];
		}
		else
		{
			FPlatformMisc::Prefetch(SpaceBasesData + ParentIndex);
			FTransform::Multiply(SpaceBasesData + BoneIndex, LocalTransformsData + BoneIndex, SpaceBasesData + ParentIndex);
		}

		checkSlow(SpaceBasesData[BoneIndex].IsRotationNormalized());
		checkSlow(!SpaceBasesData[BoneIndex].ContainsNaN());
	}
	bNeedToFlipSpaceBaseBuffers = true;
}

namespace
{
	// Compute a single bone's component-space transform by walking only its ancestor chain (exact match to FA2CSPose::GetComponentSpaceTransform
	// without allocating or copying the entire skeleton's local pose array on every setter/getter call).
	static FTransform ComputeBoneComponentSpaceTransform(const FBoneContainer& RequiredBones, const TArray<FTransform>& LocalTransforms, int32 BoneIndex)
	{
		TArray<int32, TInlineAllocator<32>> Chain;
		int32 Cur = BoneIndex;
		while (Cur >= 0 && Cur < LocalTransforms.Num())
		{
			Chain.Add(Cur);
			const int32 Parent = RequiredBones.GetParentBoneIndex(Cur);
			if (Parent < 0 || Parent == Cur)
			{
				break;
			}
			Cur = Parent;
		}
		if (Chain.IsEmpty())
		{
			return FTransform::Identity;
		}
		FTransform Result = LocalTransforms[Chain.Last()];
		for (int32 Idx = Chain.Num() - 2; Idx >= 0; --Idx)
		{
			Result = LocalTransforms[Chain[Idx]] * Result;
		}
		return Result;
	}
}

void UPoseableMeshComponent::SetBoneTransformByName(FName BoneName, const FTransform& InTransform, EBoneSpaces::Type BoneSpace)
{
	if( !GetSkinnedAsset() || !RequiredBones.IsValid() )
	{
		return;
	}

	check(!LeaderPoseComponent.IsValid()); //Shouldn't call set bone functions when we are using LeaderPoseComponent

	int32 BoneIndex = GetBoneIndex(BoneName);
	if(BoneIndex >=0 && BoneIndex < BoneSpaceTransforms.Num())
	{
		BoneSpaceTransforms[BoneIndex] = InTransform;

		// If we haven't requested local space we need to transform the position passed in
		//if(BoneSpace != EBoneSpaces::LocalSpace)
		{
			if(BoneSpace == EBoneSpaces::WorldSpace)
			{
				BoneSpaceTransforms[BoneIndex].SetToRelativeTransform(GetComponentToWorld());
			}

			int32 ParentIndex = RequiredBones.GetParentBoneIndex(BoneIndex);
			if(ParentIndex >=0)
			{
				const FTransform ParentCSTransform = ComputeBoneComponentSpaceTransform(RequiredBones, BoneSpaceTransforms, ParentIndex);
				BoneSpaceTransforms[BoneIndex].SetToRelativeTransform(ParentCSTransform);
			}

			MarkRefreshTransformDirty();
		}
	}
}

void UPoseableMeshComponent::SetBoneLocationByName(FName BoneName, FVector InLocation, EBoneSpaces::Type BoneSpace)
{
	if (!GetSkinnedAsset() || !RequiredBones.IsValid())
	{
		return;
	}
	check(!LeaderPoseComponent.IsValid());
	const int32 BoneIndex = GetBoneIndex(BoneName);
	if (BoneIndex < 0 || BoneIndex >= BoneSpaceTransforms.Num())
	{
		return;
	}
	const int32 ParentIndex = RequiredBones.GetParentBoneIndex(BoneIndex);
	const bool bHasParent = (ParentIndex >= 0);
	const FTransform ParentCSTransform = bHasParent ? ComputeBoneComponentSpaceTransform(RequiredBones, BoneSpaceTransforms, ParentIndex) : FTransform::Identity;
	FTransform CurrentTransform = bHasParent ? (BoneSpaceTransforms[BoneIndex] * ParentCSTransform) : BoneSpaceTransforms[BoneIndex];
	if (BoneSpace == EBoneSpaces::WorldSpace)
	{
		CurrentTransform = CurrentTransform * GetComponentTransform();
		CurrentTransform.SetLocation(InLocation);
		CurrentTransform.SetToRelativeTransform(GetComponentToWorld());
	}
	else
	{
		CurrentTransform.SetLocation(InLocation);
	}
	if (bHasParent)
	{
		CurrentTransform.SetToRelativeTransform(ParentCSTransform);
	}
	BoneSpaceTransforms[BoneIndex] = CurrentTransform;
	MarkRefreshTransformDirty();
}

void UPoseableMeshComponent::SetBoneRotationByName(FName BoneName, FRotator InRotation, EBoneSpaces::Type BoneSpace)
{
	if (!GetSkinnedAsset() || !RequiredBones.IsValid())
	{
		return;
	}
	check(!LeaderPoseComponent.IsValid());
	const int32 BoneIndex = GetBoneIndex(BoneName);
	if (BoneIndex < 0 || BoneIndex >= BoneSpaceTransforms.Num())
	{
		return;
	}
	const int32 ParentIndex = RequiredBones.GetParentBoneIndex(BoneIndex);
	const bool bHasParent = (ParentIndex >= 0);
	const FTransform ParentCSTransform = bHasParent ? ComputeBoneComponentSpaceTransform(RequiredBones, BoneSpaceTransforms, ParentIndex) : FTransform::Identity;
	FTransform CurrentTransform = bHasParent ? (BoneSpaceTransforms[BoneIndex] * ParentCSTransform) : BoneSpaceTransforms[BoneIndex];
	if (BoneSpace == EBoneSpaces::WorldSpace)
	{
		CurrentTransform = CurrentTransform * GetComponentTransform();
		CurrentTransform.SetRotation(FQuat(InRotation));
		CurrentTransform.SetToRelativeTransform(GetComponentToWorld());
	}
	else
	{
		CurrentTransform.SetRotation(FQuat(InRotation));
	}
	if (bHasParent)
	{
		CurrentTransform.SetToRelativeTransform(ParentCSTransform);
	}
	BoneSpaceTransforms[BoneIndex] = CurrentTransform;
	MarkRefreshTransformDirty();
}

void UPoseableMeshComponent::SetBoneScaleByName(FName BoneName, FVector InScale3D, EBoneSpaces::Type BoneSpace)
{
	if (!GetSkinnedAsset() || !RequiredBones.IsValid())
	{
		return;
	}
	check(!LeaderPoseComponent.IsValid());
	const int32 BoneIndex = GetBoneIndex(BoneName);
	if (BoneIndex < 0 || BoneIndex >= BoneSpaceTransforms.Num())
	{
		return;
	}
	const int32 ParentIndex = RequiredBones.GetParentBoneIndex(BoneIndex);
	const bool bHasParent = (ParentIndex >= 0);
	const FTransform ParentCSTransform = bHasParent ? ComputeBoneComponentSpaceTransform(RequiredBones, BoneSpaceTransforms, ParentIndex) : FTransform::Identity;
	FTransform CurrentTransform = bHasParent ? (BoneSpaceTransforms[BoneIndex] * ParentCSTransform) : BoneSpaceTransforms[BoneIndex];
	if (BoneSpace == EBoneSpaces::WorldSpace)
	{
		CurrentTransform = CurrentTransform * GetComponentTransform();
		CurrentTransform.SetScale3D(InScale3D);
		CurrentTransform.SetToRelativeTransform(GetComponentToWorld());
	}
	else
	{
		CurrentTransform.SetScale3D(InScale3D);
	}
	if (bHasParent)
	{
		CurrentTransform.SetToRelativeTransform(ParentCSTransform);
	}
	BoneSpaceTransforms[BoneIndex] = CurrentTransform;
	MarkRefreshTransformDirty();
}

template<class CompType>
FTransform GetBoneTransformByNameHelper(FName BoneName, EBoneSpaces::Type BoneSpace, FBoneContainer& RequiredBones, CompType* Component)
{
	int32 BoneIndex = Component->GetBoneIndex(BoneName);
	if (BoneIndex == INDEX_NONE)
	{
		FString Message = FString::Printf(TEXT("Invalid Bone Name '%s'"), *BoneName.ToString());
		FFrame::KismetExecutionMessage(*Message, ELogVerbosity::Warning);
		return FTransform();
	}

	/*if(BoneSpace == EBoneSpaces::LocalSpace)
	{
		return Component->BoneSpaceTransforms[i];
	}*/

	const FTransform CSTransform = ComputeBoneComponentSpaceTransform(RequiredBones, Component->GetBoneSpaceTransforms(), BoneIndex);

	if (BoneSpace == EBoneSpaces::ComponentSpace)
	{
		return CSTransform;
	}
	else
	{
		return CSTransform * Component->GetComponentTransform();
	}
}

FTransform UPoseableMeshComponent::GetBoneTransformByName(FName BoneName, EBoneSpaces::Type BoneSpace)
{
	if( !GetSkinnedAsset() || !RequiredBones.IsValid() )
	{
		return FTransform();
	}

	USkinnedMeshComponent* MPCPtr = LeaderPoseComponent.Get();
	if (MPCPtr)
	{
		if (USkeletalMeshComponent* SMC = Cast<USkeletalMeshComponent>(MPCPtr))
		{
			if (UAnimInstance* AnimInstance = SMC->GetAnimInstance())
			{
				return GetBoneTransformByNameHelper(BoneName, BoneSpace, AnimInstance->GetRequiredBones(), SMC);
			}
			FString Message = FString::Printf(TEXT("Cannot return valid bone transform. Leader Pose Component has no anim instance"));
			FFrame::KismetExecutionMessage(*Message, ELogVerbosity::Warning);
			return FTransform();
		}
		FString Message = FString::Printf(TEXT("Cannot return valid bone transform. Leader Pose Component is not of type USkeletalMeshComponent"));
		FFrame::KismetExecutionMessage(*Message, ELogVerbosity::Warning);
		return FTransform();
	}
	return GetBoneTransformByNameHelper(BoneName, BoneSpace, RequiredBones, this);
}

FVector UPoseableMeshComponent::GetBoneLocationByName(FName BoneName, EBoneSpaces::Type BoneSpace)
{
	FTransform CurrentTransform = GetBoneTransformByName(BoneName, BoneSpace);
	return CurrentTransform.GetLocation();
}

FRotator UPoseableMeshComponent::GetBoneRotationByName(FName BoneName, EBoneSpaces::Type BoneSpace)
{
	FTransform CurrentTransform = GetBoneTransformByName(BoneName, BoneSpace);
	return FRotator(CurrentTransform.GetRotation());
}

FVector UPoseableMeshComponent::GetBoneScaleByName(FName BoneName, EBoneSpaces::Type BoneSpace)
{
	FTransform CurrentTransform = GetBoneTransformByName(BoneName, BoneSpace);
	return CurrentTransform.GetScale3D();
}

void UPoseableMeshComponent::ResetBoneTransformByName(FName BoneName)
{
	if( !GetSkinnedAsset())
	{
		return;
	}

	const int32 BoneIndex = GetBoneIndex(BoneName);
	if( BoneIndex != INDEX_NONE )
	{
		BoneSpaceTransforms[BoneIndex] = GetSkinnedAsset()->GetRefSkeleton().GetRefBonePose()[BoneIndex];
	}
	else
	{
		FString Message = FString::Printf(TEXT("Invalid Bone Name '%s'"), *BoneName.ToString());
		FFrame::KismetExecutionMessage(*Message, ELogVerbosity::Warning);
	}
}

void UPoseableMeshComponent::CopyPoseFromSkeletalComponent(USkeletalMeshComponent* InComponentToCopy)
{
	if(RequiredBones.IsValid())
	{
		TArray<FTransform> LocalTransforms = InComponentToCopy->GetBoneSpaceTransforms();
		if (LocalTransforms.IsEmpty()) // during incremental unregistering this might be empty
		{
			return;
		}

		if(this->GetSkinnedAsset() == InComponentToCopy->GetSkinnedAsset()
			&& LocalTransforms.Num() == BoneSpaceTransforms.Num())
		{
			
			Exchange(BoneSpaceTransforms, LocalTransforms);
		}
		else
		{
			// The meshes don't match, search bone-by-bone (slow path)

			// first set the localatoms to ref pose from our current mesh
			BoneSpaceTransforms = GetSkinnedAsset()->GetRefSkeleton().GetRefBonePose();

			// Now overwrite any matching bones
			const int32 NumSourceBones = InComponentToCopy->GetSkinnedAsset()->GetRefSkeleton().GetNum();

			for(int32 SourceBoneIndex = 0 ; SourceBoneIndex < NumSourceBones ; ++SourceBoneIndex)
			{
				const FName SourceBoneName = InComponentToCopy->GetBoneName(SourceBoneIndex);
				const int32 TargetBoneIndex = GetBoneIndex(SourceBoneName);

				if(TargetBoneIndex != INDEX_NONE)
				{
					BoneSpaceTransforms[TargetBoneIndex] = LocalTransforms[SourceBoneIndex];
				}
			}
		}

		MarkRefreshTransformDirty();
	}
}

bool UPoseableMeshComponent::ShouldUpdateTransform(bool bLODHasChanged) const
{
	// we don't always update transform - each function when they changed will update
	return Super::ShouldUpdateTransform(bLODHasChanged) || bNeedsRefreshTransform;
}

void UPoseableMeshComponent::MarkRefreshTransformDirty()
{
	bNeedsRefreshTransform = true;
}
