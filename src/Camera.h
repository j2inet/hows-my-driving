// Perspective camera in the Z-up world.
#pragma once
#include "pch.h"
#include "MathUtil.h"

struct Camera
{
    V3 position{ 0, 0, 12 };
    float yaw = kPi * 0.5f;            // radians, direction the camera faces in the XY plane (pi/2 = north)
    float pitch = -89.9f * kDegToRad;  // radians, negative looks down
    float fovY = 60.0f * kDegToRad;
    float nearZ = 0.05f;
    float farZ = 5000.0f;

    V3 Forward() const
    {
        return { std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), std::sin(pitch) };
    }

    DirectX::XMMATRIX View() const
    {
        using namespace DirectX;
        V3 f = Forward();
        XMVECTOR eye = XMVectorSet(position.x, position.y, position.z, 1);
        XMVECTOR dir = XMVectorSet(f.x, f.y, f.z, 0);
        return XMMatrixLookToRH(eye, dir, XMVectorSet(0, 0, 1, 0));
    }

    DirectX::XMMATRIX Projection(float aspect) const
    {
        // Reversed Z: near and far are swapped so depth is 1 at the near plane and 0 at the far plane.
        // Combined with a floating-point depth buffer this keeps precision nearly constant with distance.
        return DirectX::XMMatrixPerspectiveFovRH(fovY, aspect, farZ, nearZ);
    }

    // World-space ray through a pixel.
    Ray ScreenRay(float px, float py, float width, float height) const
    {
        float ndcX = (2.0f * px / width) - 1.0f;
        float ndcY = 1.0f - (2.0f * py / height);
        float t = std::tan(fovY * 0.5f);
        float aspect = width / height;
        V3 f = Forward();
        V3 right = Normalize(Cross(f, V3(0, 0, 1)));
        V3 up = Cross(right, f);
        V3 dir = Normalize(f + right * (ndcX * t * aspect) + up * (ndcY * t));
        return { position, dir };
    }

    // Projects a world point to pixels. Returns false when the point is behind the camera.
    bool WorldToScreen(V3 p, float width, float height, float& sx, float& sy) const
    {
        using namespace DirectX;
        XMVECTOR v = XMVector3TransformCoord(XMVectorSet(p.x, p.y, p.z, 1), View() * Projection(width / height));
        V3 d = p - position;
        if (Dot(d, Forward()) <= nearZ)
            return false;
        sx = (XMVectorGetX(v) * 0.5f + 0.5f) * width;
        sy = (0.5f - XMVectorGetY(v) * 0.5f) * height;
        return true;
    }
};
