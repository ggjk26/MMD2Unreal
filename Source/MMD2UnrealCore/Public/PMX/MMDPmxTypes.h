#pragma once

#include "CoreMinimal.h"

namespace MMD
{
enum class EPmxTextEncoding : uint8
{
    Utf16Le = 0,
    Utf8 = 1
};

enum class EPmxWeightType : uint8
{
    Bdef1 = 0,
    Bdef2 = 1,
    Bdef4 = 2,
    Sdef = 3,
    Qdef = 4
};

enum class EPmxMorphType : uint8
{
    Group = 0,
    Vertex = 1,
    Bone = 2,
    UV = 3,
    AdditionalUV1 = 4,
    AdditionalUV2 = 5,
    AdditionalUV3 = 6,
    AdditionalUV4 = 7,
    Material = 8,
    Flip = 9,
    Impulse = 10
};

enum class EPmxSphereMode : uint8
{
    Disabled = 0,
    Multiply = 1,
    Add = 2,
    SubTexture = 3
};

enum class EPmxRigidBodyShape : uint8
{
    Sphere = 0,
    Box = 1,
    Capsule = 2
};

struct FMMDPmxHeader
{
    float Version = 0.0f;
    EPmxTextEncoding Encoding = EPmxTextEncoding::Utf16Le;
    uint8 AdditionalUVCount = 0;
    uint8 VertexIndexSize = 0;
    uint8 TextureIndexSize = 0;
    uint8 MaterialIndexSize = 0;
    uint8 BoneIndexSize = 0;
    uint8 MorphIndexSize = 0;
    uint8 RigidBodyIndexSize = 0;
};

struct FMMDPmxVertex
{
    FVector3f Position = FVector3f::ZeroVector;
    FVector3f Normal = FVector3f::ZeroVector;
    FVector2f UV = FVector2f::ZeroVector;
    TArray<FVector4f> AdditionalUVs;
    EPmxWeightType WeightType = EPmxWeightType::Bdef1;
    int32 BoneIndices[4] = {INDEX_NONE, INDEX_NONE, INDEX_NONE, INDEX_NONE};
    float BoneWeights[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    FVector3f SdefC = FVector3f::ZeroVector;
    FVector3f SdefR0 = FVector3f::ZeroVector;
    FVector3f SdefR1 = FVector3f::ZeroVector;
    float EdgeScale = 1.0f;
};

struct FMMDPmxMaterial
{
    FString NameJP;
    FString NameEN;
    FVector4f Diffuse = FVector4f(1, 1, 1, 1);
    FVector3f Specular = FVector3f::ZeroVector;
    float SpecularPower = 0.0f;
    FVector3f Ambient = FVector3f::ZeroVector;
    uint8 DrawFlags = 0;
    FVector4f EdgeColor = FVector4f(0, 0, 0, 0);
    float EdgeSize = 0.0f;
    int32 TextureIndex = INDEX_NONE;
    int32 SphereTextureIndex = INDEX_NONE;
    EPmxSphereMode SphereMode = EPmxSphereMode::Disabled;
    bool bSharedToon = false;
    int32 ToonTextureIndex = INDEX_NONE;
    FString Memo;
    int32 SurfaceIndexCount = 0;
};

enum class EPmxBoneFlags : uint16
{
    TailIsBone = 0x0001,
    CanRotate = 0x0002,
    CanTranslate = 0x0004,
    Visible = 0x0008,
    Enabled = 0x0010,
    IK = 0x0020,
    AppendLocal = 0x0080,
    AppendRotation = 0x0100,
    AppendTranslation = 0x0200,
    FixedAxis = 0x0400,
    LocalAxis = 0x0800,
    TransformAfterPhysics = 0x1000,
    ExternalParent = 0x2000
};
ENUM_CLASS_FLAGS(EPmxBoneFlags)

struct FMMDPmxIkLink
{
    int32 BoneIndex = INDEX_NONE;
    bool bHasLimit = false;
    FVector3f LimitMin = FVector3f::ZeroVector;
    FVector3f LimitMax = FVector3f::ZeroVector;
};

struct FMMDPmxBone
{
    FString NameJP;
    FString NameEN;
    FVector3f Position = FVector3f::ZeroVector;
    int32 ParentIndex = INDEX_NONE;
    int32 TransformLayer = 0;
    EPmxBoneFlags Flags = EPmxBoneFlags::Enabled;
    int32 TailBoneIndex = INDEX_NONE;
    FVector3f TailOffset = FVector3f::ZeroVector;
    int32 AppendParentIndex = INDEX_NONE;
    float AppendRatio = 0.0f;
    FVector3f FixedAxis = FVector3f::ZeroVector;
    FVector3f LocalAxisX = FVector3f::ForwardVector;
    FVector3f LocalAxisZ = FVector3f::UpVector;
    int32 ExternalParentKey = 0;
    int32 IkTargetIndex = INDEX_NONE;
    int32 IkLoopCount = 0;
    float IkAngleLimit = 0.0f;
    TArray<FMMDPmxIkLink> IkLinks;
};

struct FMMDPmxGroupMorphOffset
{
    int32 MorphIndex = INDEX_NONE;
    float Weight = 0.0f;
};

struct FMMDPmxVertexMorphOffset
{
    int32 VertexIndex = INDEX_NONE;
    FVector3f Offset = FVector3f::ZeroVector;
};

struct FMMDPmxBoneMorphOffset
{
    int32 BoneIndex = INDEX_NONE;
    FVector3f Translation = FVector3f::ZeroVector;
    FQuat4f Rotation = FQuat4f::Identity;
};

struct FMMDPmxUvMorphOffset
{
    int32 VertexIndex = INDEX_NONE;
    FVector4f Offset = FVector4f::Zero();
};

struct FMMDPmxMaterialMorphOffset
{
    int32 MaterialIndex = INDEX_NONE;
    uint8 Operation = 0;
    FVector4f Diffuse = FVector4f::Zero();
    FVector3f Specular = FVector3f::ZeroVector;
    float SpecularPower = 0.0f;
    FVector3f Ambient = FVector3f::ZeroVector;
    FVector4f EdgeColor = FVector4f::Zero();
    float EdgeSize = 0.0f;
    FVector4f TextureTint = FVector4f::Zero();
    FVector4f SphereTint = FVector4f::Zero();
    FVector4f ToonTint = FVector4f::Zero();
};

struct FMMDPmxImpulseMorphOffset
{
    int32 RigidBodyIndex = INDEX_NONE;
    bool bLocal = false;
    FVector3f Velocity = FVector3f::ZeroVector;
    FVector3f Torque = FVector3f::ZeroVector;
};

struct FMMDPmxMorph
{
    FString NameJP;
    FString NameEN;
    uint8 Panel = 0;
    EPmxMorphType Type = EPmxMorphType::Vertex;
    TArray<FMMDPmxGroupMorphOffset> GroupOffsets;
    TArray<FMMDPmxVertexMorphOffset> VertexOffsets;
    TArray<FMMDPmxBoneMorphOffset> BoneOffsets;
    TArray<FMMDPmxUvMorphOffset> UvOffsets;
    TArray<FMMDPmxMaterialMorphOffset> MaterialOffsets;
    TArray<FMMDPmxImpulseMorphOffset> ImpulseOffsets;
};

struct FMMDPmxDisplayElement
{
    bool bMorph = false;
    int32 Index = INDEX_NONE;
};

struct FMMDPmxDisplayFrame
{
    FString NameJP;
    FString NameEN;
    bool bSpecial = false;
    TArray<FMMDPmxDisplayElement> Elements;
};

struct FMMDPmxRigidBody
{
    FString NameJP;
    FString NameEN;
    int32 BoneIndex = INDEX_NONE;
    uint8 CollisionGroup = 0;
    uint16 NoCollisionMask = 0;
    EPmxRigidBodyShape Shape = EPmxRigidBodyShape::Sphere;
    FVector3f Size = FVector3f::ZeroVector;
    FVector3f Position = FVector3f::ZeroVector;
    FVector3f Rotation = FVector3f::ZeroVector;
    float Mass = 0.0f;
    float LinearDamping = 0.0f;
    float AngularDamping = 0.0f;
    float Restitution = 0.0f;
    float Friction = 0.0f;
    uint8 PhysicsMode = 0;
};

struct FMMDPmxJoint
{
    FString NameJP;
    FString NameEN;
    uint8 Type = 0;
    int32 RigidBodyA = INDEX_NONE;
    int32 RigidBodyB = INDEX_NONE;
    FVector3f Position = FVector3f::ZeroVector;
    FVector3f Rotation = FVector3f::ZeroVector;
    FVector3f TranslationMin = FVector3f::ZeroVector;
    FVector3f TranslationMax = FVector3f::ZeroVector;
    FVector3f RotationMin = FVector3f::ZeroVector;
    FVector3f RotationMax = FVector3f::ZeroVector;
    FVector3f SpringTranslation = FVector3f::ZeroVector;
    FVector3f SpringRotation = FVector3f::ZeroVector;
};

struct FMMDPmxSoftBody
{
    FString NameJP;
    FString NameEN;
    uint8 Shape = 0;
    int32 MaterialIndex = INDEX_NONE;
    uint8 CollisionGroup = 0;
    uint16 NoCollisionMask = 0;
    uint8 Flags = 0;
    int32 AnchorCount = 0;
    int32 PinVertexCount = 0;
};

struct FMMDPmxModel
{
    FMMDPmxHeader Header;
    FString NameJP;
    FString NameEN;
    FString CommentJP;
    FString CommentEN;
    TArray<FMMDPmxVertex> Vertices;
    TArray<int32> Indices;
    TArray<FString> Textures;
    TArray<FMMDPmxMaterial> Materials;
    TArray<FMMDPmxBone> Bones;
    TArray<FMMDPmxMorph> Morphs;
    TArray<FMMDPmxDisplayFrame> DisplayFrames;
    TArray<FMMDPmxRigidBody> RigidBodies;
    TArray<FMMDPmxJoint> Joints;
    TArray<FMMDPmxSoftBody> SoftBodies;
};
}
