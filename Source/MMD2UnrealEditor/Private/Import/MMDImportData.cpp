#include "Import/MMDImportData.h"

#include "MMDDataVersion.h"
#include "PMX/MMDPmxTypes.h"

namespace
{
template <typename TObject>
void StampCurrentCoordinateConversionVersion(TObject& Object)
{
    // Loaded assets may have omitted CoordinateConversionVersion from their
    // serialized property stream because v1 matched the old class default.
    // Do not overwrite those objects before serialization has a chance to load;
    // only genuinely new objects receive the current version stamp here.
    if (!Object.HasAnyFlags(RF_ClassDefaultObject | RF_NeedLoad))
    {
        Object.CoordinateConversionVersion = MMD::CurrentCoordinateConversionVersion;
    }
}
}


void UMMDPmxImportData::SetSourceDeformationMetadata(
    const MMD::FMMDPmxModel& Model)
{
    SdefMetadata = FMMDPmxSdefMetadata();
    QdefMetadata.Reset();

    for (int32 VertexIndex = 0; VertexIndex < Model.Vertices.Num(); ++VertexIndex)
    {
        const MMD::FMMDPmxVertex& Source = Model.Vertices[VertexIndex];
        if (Source.WeightType == MMD::EPmxWeightType::Sdef)
        {
            FMMDPmxSdefVertexMetadata& Target =
                SdefMetadata.Vertices.AddDefaulted_GetRef();
            Target.VertexIndex = VertexIndex;
            Target.Position = Source.Position;
            Target.Normal = Source.Normal;
            Target.Bone0 = Source.BoneIndices[0];
            Target.Bone1 = Source.BoneIndices[1];
            Target.C = Source.SdefC;
            Target.R0 = Source.SdefR0;
            Target.R1 = Source.SdefR1;
            Target.Bone0Weight = Source.BoneWeights[0];
        }
        else if (Source.WeightType == MMD::EPmxWeightType::Qdef)
        {
            FMMDPmxQdefVertexMetadata& Target =
                QdefMetadata.AddDefaulted_GetRef();
            Target.VertexIndex = VertexIndex;
            Target.Position = Source.Position;
            Target.Normal = Source.Normal;
            for (int32 Slot = 0; Slot < 4; ++Slot)
            {
                Target.Bones[Slot] = Source.BoneIndices[Slot];
                Target.Weights[Slot] = Source.BoneWeights[Slot];
            }
        }
    }

    SdefMetadata.bHasSdefData = !SdefMetadata.Vertices.IsEmpty();
    SdefMetadata.bNativeSkinBaked = false;
}

void UMMDPmxImportData::PostInitProperties()
{
    Super::PostInitProperties();
    StampCurrentCoordinateConversionVersion(*this);
}

void UMMDVmdAssetUserData::PostInitProperties()
{
    Super::PostInitProperties();
    StampCurrentCoordinateConversionVersion(*this);
}
