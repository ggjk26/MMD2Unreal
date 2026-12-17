#include "PMX/MMDPmxParser.h"

#include "Encoding/MMDEncoding.h"
#include "MMDBinaryReader.h"
#include "Misc/FileHelper.h"

namespace
{
using namespace MMD;

constexpr int32 MaxVertices = 20'000'000;
constexpr int32 MaxIndices = 60'000'000;
constexpr int32 MaxItems = 2'000'000;
constexpr int32 MaxTextBytes = 64 * 1024 * 1024;

bool ReadText(FMMDBinaryReader& Reader, EPmxTextEncoding TextEncoding, FString& OutText)
{
    int32 ByteCount = 0;
    if (!Reader.Read(ByteCount))
    {
        return false;
    }
    if (ByteCount < 0 || ByteCount > MaxTextBytes)
    {
        Reader.Fail(FString::Printf(TEXT("Invalid PMX text byte count: %d"), ByteCount));
        return false;
    }

    TConstArrayView<uint8> Bytes;
    if (!Reader.ReadBytes(ByteCount, Bytes))
    {
        return false;
    }

    const bool bDecoded = TextEncoding == EPmxTextEncoding::Utf8
        ? MMD::Encoding::DecodeUtf8(Bytes, OutText)
        : MMD::Encoding::DecodeUtf16Le(Bytes, OutText);
    if (!bDecoded)
    {
        Reader.Fail(TEXT("Invalid PMX encoded text"));
    }
    return bDecoded;
}

bool ReadHeader(FMMDBinaryReader& Reader, FMMDPmxHeader& OutHeader)
{
    TConstArrayView<uint8> Signature;
    if (!Reader.ReadBytes(4, Signature) || Signature[0] != 'P' || Signature[1] != 'M' || Signature[2] != 'X' || Signature[3] != ' ')
    {
        Reader.Fail(TEXT("Not a PMX file (expected 'PMX ' signature)"));
        return false;
    }

    if (!Reader.Read(OutHeader.Version) || !FMath::IsFinite(OutHeader.Version) || OutHeader.Version < 1.99f || OutHeader.Version > 2.11f)
    {
        Reader.Fail(TEXT("Unsupported PMX version; expected 2.0 or 2.1"));
        return false;
    }

    uint8 HeaderSize = 0;
    if (!Reader.Read(HeaderSize) || HeaderSize < 8)
    {
        Reader.Fail(TEXT("Invalid PMX global header size"));
        return false;
    }

    TConstArrayView<uint8> Globals;
    if (!Reader.ReadBytes(HeaderSize, Globals))
    {
        return false;
    }

    if (Globals[0] > 1 || Globals[1] > 4)
    {
        Reader.Fail(TEXT("Invalid PMX text encoding or additional UV count"));
        return false;
    }
    OutHeader.Encoding = static_cast<EPmxTextEncoding>(Globals[0]);
    OutHeader.AdditionalUVCount = Globals[1];
    OutHeader.VertexIndexSize = Globals[2];
    OutHeader.TextureIndexSize = Globals[3];
    OutHeader.MaterialIndexSize = Globals[4];
    OutHeader.BoneIndexSize = Globals[5];
    OutHeader.MorphIndexSize = Globals[6];
    OutHeader.RigidBodyIndexSize = Globals[7];

    const auto IsIndexSize = [](uint8 Size) { return Size == 1 || Size == 2 || Size == 4; };
    if (!IsIndexSize(OutHeader.VertexIndexSize) || !IsIndexSize(OutHeader.TextureIndexSize) ||
        !IsIndexSize(OutHeader.MaterialIndexSize) || !IsIndexSize(OutHeader.BoneIndexSize) ||
        !IsIndexSize(OutHeader.MorphIndexSize) || !IsIndexSize(OutHeader.RigidBodyIndexSize))
    {
        Reader.Fail(TEXT("PMX contains an unsupported index size"));
        return false;
    }
    return true;
}

bool ReadVertices(FMMDBinaryReader& Reader, const FMMDPmxHeader& Header, TArray<FMMDPmxVertex>& OutVertices)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxVertices, TEXT("vertex"))) return false;
    OutVertices.SetNum(Count);

    for (int32 VertexIndex = 0; VertexIndex < Count; ++VertexIndex)
    {
        FMMDPmxVertex& Vertex = OutVertices[VertexIndex];
        if (!Reader.ReadVector3(Vertex.Position) || !Reader.ReadVector3(Vertex.Normal) || !Reader.ReadVector2(Vertex.UV)) return false;

        Vertex.AdditionalUVs.SetNum(Header.AdditionalUVCount);
        for (FVector4f& AdditionalUV : Vertex.AdditionalUVs)
        {
            if (!Reader.ReadVector4(AdditionalUV)) return false;
        }

        uint8 WeightType = 0;
        if (!Reader.Read(WeightType) || WeightType > static_cast<uint8>(EPmxWeightType::Qdef))
        {
            Reader.Fail(FString::Printf(TEXT("Invalid weight type at vertex %d"), VertexIndex));
            return false;
        }
        Vertex.WeightType = static_cast<EPmxWeightType>(WeightType);

        switch (Vertex.WeightType)
        {
        case EPmxWeightType::Bdef1:
            if (!Reader.ReadSignedIndex(Header.BoneIndexSize, Vertex.BoneIndices[0])) return false;
            Vertex.BoneWeights[0] = 1.0f;
            break;
        case EPmxWeightType::Bdef2:
            if (!Reader.ReadSignedIndex(Header.BoneIndexSize, Vertex.BoneIndices[0]) ||
                !Reader.ReadSignedIndex(Header.BoneIndexSize, Vertex.BoneIndices[1]) ||
                !Reader.Read(Vertex.BoneWeights[0])) return false;
            Vertex.BoneWeights[1] = 1.0f - Vertex.BoneWeights[0];
            break;
        case EPmxWeightType::Bdef4:
        case EPmxWeightType::Qdef:
            for (int32 Index = 0; Index < 4; ++Index)
            {
                if (!Reader.ReadSignedIndex(Header.BoneIndexSize, Vertex.BoneIndices[Index])) return false;
            }
            for (float& Weight : Vertex.BoneWeights)
            {
                if (!Reader.Read(Weight)) return false;
            }
            break;
        case EPmxWeightType::Sdef:
            if (!Reader.ReadSignedIndex(Header.BoneIndexSize, Vertex.BoneIndices[0]) ||
                !Reader.ReadSignedIndex(Header.BoneIndexSize, Vertex.BoneIndices[1]) ||
                !Reader.Read(Vertex.BoneWeights[0]) ||
                !Reader.ReadVector3(Vertex.SdefC) || !Reader.ReadVector3(Vertex.SdefR0) || !Reader.ReadVector3(Vertex.SdefR1)) return false;
            Vertex.BoneWeights[1] = 1.0f - Vertex.BoneWeights[0];
            break;
        }
        if (!Reader.Read(Vertex.EdgeScale)) return false;
    }
    return true;
}

bool ReadIndices(FMMDBinaryReader& Reader, const FMMDPmxHeader& Header, TArray<int32>& OutIndices)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxIndices, TEXT("surface index"))) return false;
    if ((Count % 3) != 0)
    {
        Reader.Fail(TEXT("PMX surface index count is not divisible by three"));
        return false;
    }
    OutIndices.SetNumUninitialized(Count);
    for (int32& Index : OutIndices)
    {
        if (!Reader.ReadUnsignedIndex(Header.VertexIndexSize, Index)) return false;
    }
    return true;
}

bool ReadTextures(FMMDBinaryReader& Reader, const FMMDPmxHeader& Header, TArray<FString>& OutTextures)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxItems, TEXT("texture"))) return false;
    OutTextures.SetNum(Count);
    for (FString& Texture : OutTextures)
    {
        if (!ReadText(Reader, Header.Encoding, Texture)) return false;
    }
    return true;
}

bool ReadMaterials(FMMDBinaryReader& Reader, const FMMDPmxHeader& Header, TArray<FMMDPmxMaterial>& OutMaterials)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxItems, TEXT("material"))) return false;
    OutMaterials.SetNum(Count);
    for (FMMDPmxMaterial& Material : OutMaterials)
    {
        uint8 SphereMode = 0;
        uint8 ToonMode = 0;
        if (!ReadText(Reader, Header.Encoding, Material.NameJP) || !ReadText(Reader, Header.Encoding, Material.NameEN) ||
            !Reader.ReadVector4(Material.Diffuse) || !Reader.ReadVector3(Material.Specular) || !Reader.Read(Material.SpecularPower) ||
            !Reader.ReadVector3(Material.Ambient) || !Reader.Read(Material.DrawFlags) || !Reader.ReadVector4(Material.EdgeColor) ||
            !Reader.Read(Material.EdgeSize) || !Reader.ReadSignedIndex(Header.TextureIndexSize, Material.TextureIndex) ||
            !Reader.ReadSignedIndex(Header.TextureIndexSize, Material.SphereTextureIndex) || !Reader.Read(SphereMode) || !Reader.Read(ToonMode)) return false;

        if (SphereMode > static_cast<uint8>(EPmxSphereMode::SubTexture) || ToonMode > 1)
        {
            Reader.Fail(TEXT("Invalid PMX material sphere or toon mode"));
            return false;
        }
        Material.SphereMode = static_cast<EPmxSphereMode>(SphereMode);
        Material.bSharedToon = ToonMode != 0;
        if (Material.bSharedToon)
        {
            uint8 ToonIndex = 0;
            if (!Reader.Read(ToonIndex) || ToonIndex > 9)
            {
                Reader.Fail(TEXT("Invalid shared toon index"));
                return false;
            }
            Material.ToonTextureIndex = ToonIndex;
        }
        else if (!Reader.ReadSignedIndex(Header.TextureIndexSize, Material.ToonTextureIndex))
        {
            return false;
        }
        if (!ReadText(Reader, Header.Encoding, Material.Memo) || !Reader.Read(Material.SurfaceIndexCount) || Material.SurfaceIndexCount < 0)
        {
            Reader.Fail(TEXT("Invalid PMX material surface count"));
            return false;
        }
    }
    return true;
}

bool ReadBones(FMMDBinaryReader& Reader, const FMMDPmxHeader& Header, TArray<FMMDPmxBone>& OutBones)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxItems, TEXT("bone"))) return false;
    OutBones.SetNum(Count);
    for (FMMDPmxBone& Bone : OutBones)
    {
        uint16 RawFlags = 0;
        if (!ReadText(Reader, Header.Encoding, Bone.NameJP) || !ReadText(Reader, Header.Encoding, Bone.NameEN) ||
            !Reader.ReadVector3(Bone.Position) || !Reader.ReadSignedIndex(Header.BoneIndexSize, Bone.ParentIndex) ||
            !Reader.Read(Bone.TransformLayer) || !Reader.Read(RawFlags)) return false;
        Bone.Flags = static_cast<EPmxBoneFlags>(RawFlags);

        if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::TailIsBone))
        {
            if (!Reader.ReadSignedIndex(Header.BoneIndexSize, Bone.TailBoneIndex)) return false;
        }
        else if (!Reader.ReadVector3(Bone.TailOffset))
        {
            return false;
        }

        if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::AppendRotation | EPmxBoneFlags::AppendTranslation))
        {
            if (!Reader.ReadSignedIndex(Header.BoneIndexSize, Bone.AppendParentIndex) || !Reader.Read(Bone.AppendRatio)) return false;
        }
        if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::FixedAxis) && !Reader.ReadVector3(Bone.FixedAxis)) return false;
        if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::LocalAxis) &&
            (!Reader.ReadVector3(Bone.LocalAxisX) || !Reader.ReadVector3(Bone.LocalAxisZ))) return false;
        if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::ExternalParent) && !Reader.Read(Bone.ExternalParentKey)) return false;

        if (EnumHasAnyFlags(Bone.Flags, EPmxBoneFlags::IK))
        {
            int32 LinkCount = 0;
            if (!Reader.ReadSignedIndex(Header.BoneIndexSize, Bone.IkTargetIndex) || !Reader.Read(Bone.IkLoopCount) ||
                !Reader.Read(Bone.IkAngleLimit) || !Reader.ReadCount(LinkCount, MaxItems, TEXT("IK link"))) return false;
            Bone.IkLinks.SetNum(LinkCount);
            for (FMMDPmxIkLink& Link : Bone.IkLinks)
            {
                uint8 HasLimit = 0;
                if (!Reader.ReadSignedIndex(Header.BoneIndexSize, Link.BoneIndex) || !Reader.Read(HasLimit) || HasLimit > 1) return false;
                Link.bHasLimit = HasLimit != 0;
                if (Link.bHasLimit && (!Reader.ReadVector3(Link.LimitMin) || !Reader.ReadVector3(Link.LimitMax))) return false;
            }
        }
    }
    return true;
}

bool ReadMorphs(FMMDBinaryReader& Reader, const FMMDPmxHeader& Header, TArray<FMMDPmxMorph>& OutMorphs)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxItems, TEXT("morph"))) return false;
    OutMorphs.SetNum(Count);
    for (FMMDPmxMorph& Morph : OutMorphs)
    {
        uint8 RawType = 0;
        int32 OffsetCount = 0;
        if (!ReadText(Reader, Header.Encoding, Morph.NameJP) || !ReadText(Reader, Header.Encoding, Morph.NameEN) ||
            !Reader.Read(Morph.Panel) || !Reader.Read(RawType) || RawType > static_cast<uint8>(EPmxMorphType::Impulse) ||
            !Reader.ReadCount(OffsetCount, MaxItems, TEXT("morph offset"))) return false;
        Morph.Type = static_cast<EPmxMorphType>(RawType);

        switch (Morph.Type)
        {
        case EPmxMorphType::Group:
        case EPmxMorphType::Flip:
            Morph.GroupOffsets.SetNum(OffsetCount);
            for (FMMDPmxGroupMorphOffset& Offset : Morph.GroupOffsets)
            {
                if (!Reader.ReadSignedIndex(Header.MorphIndexSize, Offset.MorphIndex) || !Reader.Read(Offset.Weight)) return false;
            }
            break;
        case EPmxMorphType::Vertex:
            Morph.VertexOffsets.SetNum(OffsetCount);
            for (FMMDPmxVertexMorphOffset& Offset : Morph.VertexOffsets)
            {
                if (!Reader.ReadUnsignedIndex(Header.VertexIndexSize, Offset.VertexIndex) || !Reader.ReadVector3(Offset.Offset)) return false;
            }
            break;
        case EPmxMorphType::Bone:
            Morph.BoneOffsets.SetNum(OffsetCount);
            for (FMMDPmxBoneMorphOffset& Offset : Morph.BoneOffsets)
            {
                if (!Reader.ReadSignedIndex(Header.BoneIndexSize, Offset.BoneIndex) || !Reader.ReadVector3(Offset.Translation) || !Reader.ReadQuat(Offset.Rotation)) return false;
            }
            break;
        case EPmxMorphType::UV:
        case EPmxMorphType::AdditionalUV1:
        case EPmxMorphType::AdditionalUV2:
        case EPmxMorphType::AdditionalUV3:
        case EPmxMorphType::AdditionalUV4:
            Morph.UvOffsets.SetNum(OffsetCount);
            for (FMMDPmxUvMorphOffset& Offset : Morph.UvOffsets)
            {
                if (!Reader.ReadUnsignedIndex(Header.VertexIndexSize, Offset.VertexIndex) || !Reader.ReadVector4(Offset.Offset)) return false;
            }
            break;
        case EPmxMorphType::Material:
            Morph.MaterialOffsets.SetNum(OffsetCount);
            for (FMMDPmxMaterialMorphOffset& Offset : Morph.MaterialOffsets)
            {
                if (!Reader.ReadSignedIndex(Header.MaterialIndexSize, Offset.MaterialIndex) || !Reader.Read(Offset.Operation) ||
                    !Reader.ReadVector4(Offset.Diffuse) || !Reader.ReadVector3(Offset.Specular) || !Reader.Read(Offset.SpecularPower) ||
                    !Reader.ReadVector3(Offset.Ambient) || !Reader.ReadVector4(Offset.EdgeColor) || !Reader.Read(Offset.EdgeSize) ||
                    !Reader.ReadVector4(Offset.TextureTint) || !Reader.ReadVector4(Offset.SphereTint) || !Reader.ReadVector4(Offset.ToonTint)) return false;
            }
            break;
        case EPmxMorphType::Impulse:
            Morph.ImpulseOffsets.SetNum(OffsetCount);
            for (FMMDPmxImpulseMorphOffset& Offset : Morph.ImpulseOffsets)
            {
                uint8 Local = 0;
                if (!Reader.ReadSignedIndex(Header.RigidBodyIndexSize, Offset.RigidBodyIndex) || !Reader.Read(Local) ||
                    !Reader.ReadVector3(Offset.Velocity) || !Reader.ReadVector3(Offset.Torque)) return false;
                Offset.bLocal = Local != 0;
            }
            break;
        }
    }
    return true;
}

bool ReadDisplayFrames(FMMDBinaryReader& Reader, const FMMDPmxHeader& Header, TArray<FMMDPmxDisplayFrame>& OutFrames)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxItems, TEXT("display frame"))) return false;
    OutFrames.SetNum(Count);
    for (FMMDPmxDisplayFrame& Frame : OutFrames)
    {
        uint8 Special = 0;
        int32 ElementCount = 0;
        if (!ReadText(Reader, Header.Encoding, Frame.NameJP) || !ReadText(Reader, Header.Encoding, Frame.NameEN) ||
            !Reader.Read(Special) || !Reader.ReadCount(ElementCount, MaxItems, TEXT("display element"))) return false;
        Frame.bSpecial = Special != 0;
        Frame.Elements.SetNum(ElementCount);
        for (FMMDPmxDisplayElement& Element : Frame.Elements)
        {
            uint8 Type = 0;
            if (!Reader.Read(Type) || Type > 1) return false;
            Element.bMorph = Type != 0;
            if (Element.bMorph)
            {
                if (!Reader.ReadSignedIndex(Header.MorphIndexSize, Element.Index)) return false;
            }
            else if (!Reader.ReadSignedIndex(Header.BoneIndexSize, Element.Index)) return false;
        }
    }
    return true;
}

bool ReadRigidBodies(FMMDBinaryReader& Reader, const FMMDPmxHeader& Header, TArray<FMMDPmxRigidBody>& OutBodies)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxItems, TEXT("rigid body"))) return false;
    OutBodies.SetNum(Count);
    for (FMMDPmxRigidBody& Body : OutBodies)
    {
        uint8 Shape = 0;
        if (!ReadText(Reader, Header.Encoding, Body.NameJP) || !ReadText(Reader, Header.Encoding, Body.NameEN) ||
            !Reader.ReadSignedIndex(Header.BoneIndexSize, Body.BoneIndex) || !Reader.Read(Body.CollisionGroup) ||
            !Reader.Read(Body.NoCollisionMask) || !Reader.Read(Shape) || Shape > static_cast<uint8>(EPmxRigidBodyShape::Capsule) ||
            !Reader.ReadVector3(Body.Size) || !Reader.ReadVector3(Body.Position) || !Reader.ReadVector3(Body.Rotation) ||
            !Reader.Read(Body.Mass) || !Reader.Read(Body.LinearDamping) || !Reader.Read(Body.AngularDamping) ||
            !Reader.Read(Body.Restitution) || !Reader.Read(Body.Friction) || !Reader.Read(Body.PhysicsMode)) return false;
        Body.Shape = static_cast<EPmxRigidBodyShape>(Shape);
    }
    return true;
}

bool ReadJoints(FMMDBinaryReader& Reader, const FMMDPmxHeader& Header, TArray<FMMDPmxJoint>& OutJoints)
{
    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxItems, TEXT("joint"))) return false;
    OutJoints.SetNum(Count);
    for (FMMDPmxJoint& Joint : OutJoints)
    {
        if (!ReadText(Reader, Header.Encoding, Joint.NameJP) || !ReadText(Reader, Header.Encoding, Joint.NameEN) ||
            !Reader.Read(Joint.Type) || !Reader.ReadSignedIndex(Header.RigidBodyIndexSize, Joint.RigidBodyA) ||
            !Reader.ReadSignedIndex(Header.RigidBodyIndexSize, Joint.RigidBodyB) || !Reader.ReadVector3(Joint.Position) ||
            !Reader.ReadVector3(Joint.Rotation) || !Reader.ReadVector3(Joint.TranslationMin) || !Reader.ReadVector3(Joint.TranslationMax) ||
            !Reader.ReadVector3(Joint.RotationMin) || !Reader.ReadVector3(Joint.RotationMax) ||
            !Reader.ReadVector3(Joint.SpringTranslation) || !Reader.ReadVector3(Joint.SpringRotation)) return false;
    }
    return true;
}

bool ReadSoftBodies(FMMDBinaryReader& Reader, const FMMDPmxHeader& Header, TArray<FMMDPmxSoftBody>& OutBodies)
{
    if (Header.Version < 2.099f || Reader.Remaining() == 0)
    {
        return true;
    }

    int32 Count = 0;
    if (!Reader.ReadCount(Count, MaxItems, TEXT("soft body"))) return false;
    OutBodies.SetNum(Count);
    for (FMMDPmxSoftBody& Body : OutBodies)
    {
        int32 TempInt = 0;
        float TempFloat = 0.0f;
        if (!ReadText(Reader, Header.Encoding, Body.NameJP) || !ReadText(Reader, Header.Encoding, Body.NameEN) ||
            !Reader.Read(Body.Shape) || !Reader.ReadSignedIndex(Header.MaterialIndexSize, Body.MaterialIndex) ||
            !Reader.Read(Body.CollisionGroup) || !Reader.Read(Body.NoCollisionMask) || !Reader.Read(Body.Flags) ||
            !Reader.Read(TempInt) || !Reader.Read(TempInt) || !Reader.Read(TempFloat) || !Reader.Read(TempFloat) || !Reader.Read(TempInt)) return false;

        for (int32 Index = 0; Index < 12 + 6; ++Index) if (!Reader.Read(TempFloat)) return false;
        for (int32 Index = 0; Index < 4; ++Index) if (!Reader.Read(TempInt)) return false;
        for (int32 Index = 0; Index < 3; ++Index) if (!Reader.Read(TempFloat)) return false;

        if (!Reader.ReadCount(Body.AnchorCount, MaxItems, TEXT("soft body anchor"))) return false;
        for (int32 Index = 0; Index < Body.AnchorCount; ++Index)
        {
            int32 RigidBodyIndex = INDEX_NONE;
            int32 VertexIndex = INDEX_NONE;
            uint8 NearMode = 0;
            if (!Reader.ReadSignedIndex(Header.RigidBodyIndexSize, RigidBodyIndex) ||
                !Reader.ReadUnsignedIndex(Header.VertexIndexSize, VertexIndex) || !Reader.Read(NearMode)) return false;
        }
        if (!Reader.ReadCount(Body.PinVertexCount, MaxItems, TEXT("soft body pin"))) return false;
        for (int32 Index = 0; Index < Body.PinVertexCount; ++Index)
        {
            int32 VertexIndex = INDEX_NONE;
            if (!Reader.ReadUnsignedIndex(Header.VertexIndexSize, VertexIndex)) return false;
        }
    }
    return true;
}

void ValidateModel(const FMMDPmxModel& Model, FMMDParseResult& Result)
{
    for (int32 Index = 0; Index < Model.Indices.Num(); ++Index)
    {
        if (!Model.Vertices.IsValidIndex(Model.Indices[Index]))
        {
            Result.Warnings.Add(FString::Printf(TEXT("Surface index %d references invalid vertex %d"), Index, Model.Indices[Index]));
            break;
        }
    }

    int64 MaterialIndexCount = 0;
    for (const FMMDPmxMaterial& Material : Model.Materials) MaterialIndexCount += Material.SurfaceIndexCount;
    if (MaterialIndexCount != Model.Indices.Num())
    {
        Result.Warnings.Add(FString::Printf(TEXT("Material surface total %lld differs from index count %d"), MaterialIndexCount, Model.Indices.Num()));
    }

    int32 InvalidWeightVertices = 0;
    for (const FMMDPmxVertex& Vertex : Model.Vertices)
    {
        float Sum = 0.0f;
        for (int32 Influence = 0; Influence < 4; ++Influence)
        {
            if (Vertex.BoneIndices[Influence] != INDEX_NONE)
            {
                if (!Model.Bones.IsValidIndex(Vertex.BoneIndices[Influence]) || !FMath::IsFinite(Vertex.BoneWeights[Influence]))
                {
                    ++InvalidWeightVertices;
                    break;
                }
                Sum += Vertex.BoneWeights[Influence];
            }
        }
        if (!FMath::IsFinite(Sum) || Sum <= UE_SMALL_NUMBER)
        {
            ++InvalidWeightVertices;
        }
    }
    if (InvalidWeightVertices > 0)
    {
        Result.Warnings.Add(FString::Printf(TEXT("%d vertices contain invalid skin influences; importer will repair them"), InvalidWeightVertices));
    }
}
}

MMD::FMMDParseResult MMD::FMMDPmxParser::ParseFile(const FString& Filename, FMMDPmxModel& OutModel)
{
    TArray<uint8> Bytes;
    if (!FFileHelper::LoadFileToArray(Bytes, *Filename))
    {
        return FMMDParseResult::Failure(0, FString::Printf(TEXT("Unable to read PMX file: %s"), *Filename));
    }
    return ParseBytes(Bytes, OutModel);
}

MMD::FMMDParseResult MMD::FMMDPmxParser::ParseBytes(TConstArrayView<uint8> Bytes, FMMDPmxModel& OutModel)
{
    OutModel = FMMDPmxModel{};
    FMMDBinaryReader Reader(Bytes);
    if (!ReadHeader(Reader, OutModel.Header) ||
        !ReadText(Reader, OutModel.Header.Encoding, OutModel.NameJP) ||
        !ReadText(Reader, OutModel.Header.Encoding, OutModel.NameEN) ||
        !ReadText(Reader, OutModel.Header.Encoding, OutModel.CommentJP) ||
        !ReadText(Reader, OutModel.Header.Encoding, OutModel.CommentEN) ||
        !ReadVertices(Reader, OutModel.Header, OutModel.Vertices) ||
        !ReadIndices(Reader, OutModel.Header, OutModel.Indices) ||
        !ReadTextures(Reader, OutModel.Header, OutModel.Textures) ||
        !ReadMaterials(Reader, OutModel.Header, OutModel.Materials) ||
        !ReadBones(Reader, OutModel.Header, OutModel.Bones) ||
        !ReadMorphs(Reader, OutModel.Header, OutModel.Morphs) ||
        !ReadDisplayFrames(Reader, OutModel.Header, OutModel.DisplayFrames) ||
        !ReadRigidBodies(Reader, OutModel.Header, OutModel.RigidBodies) ||
        !ReadJoints(Reader, OutModel.Header, OutModel.Joints) ||
        !ReadSoftBodies(Reader, OutModel.Header, OutModel.SoftBodies))
    {
        return FMMDParseResult::Failure(Reader.Tell(), Reader.GetError());
    }

    FMMDParseResult Result = FMMDParseResult::Success();
    if (Reader.Remaining() > 0)
    {
        Result.Warnings.Add(FString::Printf(TEXT("PMX has %lld unparsed trailing bytes"), Reader.Remaining()));
    }
    ValidateModel(OutModel, Result);
    return Result;
}
