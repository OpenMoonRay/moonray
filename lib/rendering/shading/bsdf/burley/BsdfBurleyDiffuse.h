// Copyright 2023-2024 DreamWorks Animation LLC
// SPDX-License-Identifier: Apache-2.0

///
/// @file BsdfBurleyDiffuse.h
/// $Id$
///

#pragma once

#include "../Bsdf.h"
#include "../BsdfSlice.h"
#include <moonray/rendering/shading/PbrValidity.h>
#include <moonray/rendering/shading/Util.h>


#include <scene_rdl2/common/math/Color.h>
#include <scene_rdl2/common/math/ReferenceFrame.h>
#include <scene_rdl2/common/math/Vec3.h>
#include <scene_rdl2/common/platform/IspcUtil.h>

namespace moonray {
namespace shading {

static finline float
burleyDiffusePow5(const float x)
{
    const float x2 = x * x;
    return x2 * x2 * x;
}

static finline float
burleyDiffuseFresnelFactor(const float cosTheta, const float fd90)
{
    return 1.0f + (fd90 - 1.0f) * burleyDiffusePow5(1.0f - cosTheta);
}

/// refer to the burley diffuse implementation of MaterialX
/// https://github.com/AcademySoftwareFoundation/MaterialX/blob/main/libraries/pbrlib/genglsl/lib/mx_microfacet_diffuse.glsl
static finline float
burleyDiffuseDirectionalAlbedo(const float cosThetaWo, const float roughness)
{
    const float x = cosThetaWo;
    const float fit0 = 0.97619f - 0.488095f * burleyDiffusePow5(1.0f - x);
    const float fit1 = 1.55754f + (-2.02221f + (2.56283f - 1.06244f * x) * x) * x;
    return fit0 + roughness * (fit1 - fit0);
}

///
/// @class BurleyDiffuseBsdfLobe BsdfBurleyDiffuse.h <shading/bsdf/burley/BsdfBurleyDiffuse.h>
/// @brief The Burley diffuse brdf
///
class BurleyDiffuseBsdfLobe : public BsdfLobe
{
public:
    // Constructor / Destructor
    BurleyDiffuseBsdfLobe(const scene_rdl2::math::Vec3f &N, const scene_rdl2::math::Color& albedo, float roughness) :
        BsdfLobe(Type(REFLECTION | DIFFUSE),
                 DifferentialFlags(IGNORES_INCOMING_DIFFERENTIALS), false,
                 PROPERTY_NORMAL | PROPERTY_ROUGHNESS | PROPERTY_PBR_VALIDITY),
        mFrame(N),
        mAlbedo(albedo),
        mRoughness(roughness)
    {}

    // BsdfLobe API
    finline scene_rdl2::math::Color eval(const BsdfSlice &slice, const scene_rdl2::math::Vec3f &wi, float *pdf = NULL) const override
    {
        const scene_rdl2::math::Vec3f &N = mFrame.getN();
        const scene_rdl2::math::Vec3f &wo = slice.getWo();
        const float cosThetaWi = scene_rdl2::math::max(dot(N, wi), 0.0f);
        // pdf uses cosine term to match cosine-weighted sampling in sample().
        if (pdf != NULL) {
            *pdf = cosThetaWi * scene_rdl2::math::sOneOverPi;
        }
        const float cosThetaWo = scene_rdl2::math::max(dot(N, wo), 0.0f);
        const float cos2ThetaD = scene_rdl2::math::max(0.5f * (1.0f + dot(wi, wo)), 0.0f);
        const float fd90 = 0.5f + 2.0f * mRoughness * cos2ThetaD;
        const float burley = burleyDiffuseFresnelFactor(cosThetaWi, fd90) *
                             burleyDiffuseFresnelFactor(cosThetaWo, fd90);

        const float Gs = slice.computeShadowTerminatorFix(N, wi);

        return Gs * mAlbedo * computeScaleAndFresnel(cosThetaWo) *
               scene_rdl2::math::sOneOverPi * burley *
               (slice.getIncludeCosineTerm()  ?  cosThetaWi  :  1.0f);
    }


    finline scene_rdl2::math::Color sample(const BsdfSlice &slice, float r1, float r2,
            scene_rdl2::math::Vec3f &wi, float &pdf) const override
    {
        wi = mFrame.localToGlobal(sampleLocalHemisphereCosine(r1, r2));
        return eval(slice, wi, &pdf);
    }


    finline scene_rdl2::math::Color albedo(const BsdfSlice &slice) const override
    {
        float cosThetaWo = scene_rdl2::math::max(dot(mFrame.getN(), slice.getWo()), 0.0f);
        return computeScaleAndFresnel(cosThetaWo) * mAlbedo * burleyDiffuseDirectionalAlbedo(cosThetaWo, mRoughness);
    }

    // no surface curvature required
    finline void differentials(const scene_rdl2::math::Vec3f &wo, const scene_rdl2::math::Vec3f &wi,
            float r1, float r2, const scene_rdl2::math::Vec3f &dNdx, const scene_rdl2::math::Vec3f &dNdy,
            scene_rdl2::math::Vec3f &dDdx, scene_rdl2::math::Vec3f &dDdy) const override
    {
        localHemisphereCosineDifferentials(r1, r2, dDdx, dDdy);

        // The differentials form rectangles which get long and thin close
        // to the hemisphere pole and equator. We prefer having ray
        // differentials that form a square, but preserve the ray footprint.
        squarifyRectangle(dDdx, dDdy);

        dDdx = mFrame.localToGlobal(dDdx);
        dDdy = mFrame.localToGlobal(dDdy);
    }

    bool getProperty(Property property, float *dest) const override
    {
        bool handled = true;

        switch (property)
        {
        case PROPERTY_ROUGHNESS:
            *dest       = 1.0f;
            *(dest + 1) = 1.0f;
            break;
        case PROPERTY_NORMAL:
            {
                const scene_rdl2::math::Vec3f &N = mFrame.getN();
                *dest       = N.x;
                *(dest + 1) = N.y;
                *(dest + 2) = N.z;
            }
            break;
        case PROPERTY_PBR_VALIDITY:
            {
                scene_rdl2::math::Color res = computeAlbedoPbrValidity(mAlbedo);
                *dest       = res.r;
                *(dest + 1) = res.g;
                *(dest + 2) = res.b;
            }
        break;
        case PROPERTY_COLOR:
            {
                // albedo isn't included in mScale
                scene_rdl2::math::Color result = mAlbedo * computeScaleAndFresnel(1.f);
                *dest       = result.r;
                *(dest + 1) = result.g;
                *(dest + 2) = result.b;
            }
            break;
        default:
            handled = BsdfLobe::getProperty(property, dest);
            break;
        }

        return handled;
    }

    void show(std::ostream& os, const std::string& indent) const override
    {
        const scene_rdl2::math::Color& scale = getScale();
        const scene_rdl2::math::Vec3f& N = mFrame.getN();
        const Fresnel * const fresnel = getFresnel();

        os << indent << "[BurleyDiffuseBsdfLobe] (reflection)\n";
        os << indent << "    " << "scale: "
            << scale.r << " " << scale.g << " " << scale.b << "\n";
        os << indent << "    " << "N: "
            << N.x << " " << N.y << " " << N.z << "\n";
        os << indent << "    " << "albedo: "
            << mAlbedo.r << " " << mAlbedo.g << " " << mAlbedo.b << "\n";
        os << indent << "    " << "roughness: " << mRoughness << "\n";
        if (fresnel) {
            fresnel->show(os, indent + "    ");
        }
    }

protected:
    scene_rdl2::math::ReferenceFrame mFrame;
    scene_rdl2::math::Color mAlbedo;
    float mRoughness;
};


} // namespace shading
} // namespace moonray

