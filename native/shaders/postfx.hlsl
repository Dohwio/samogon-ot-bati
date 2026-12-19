// САМОГОН ОТ БАТИ · пост-эффекты игрового пайплайна (HLSL, шейдерная модель6.0)
//
// Назначение: этот шейдер компилируется DXC (fxc.exe / dxc.exe) и подключается
// на стороне игры (Direct3D 12) — лаунчер C++/SDL3 только управляет конвейером:
// рантаймы (Agility SDK, Streamline, FidelityFX), конфиг и запуск.
//
//   dxc -T ps_6_0 -E PSMain postfx.fx -Fo postfx.bin
//
// Вход: полноэкранный треугольник, выход: HDR->LDR тонмап + виньетка + микро-резкость.
// Работает после апскейла (DLSS/FSR) и перед UI-слойом.

Texture2D<float4> InputTex : register(t0);
SamplerState LinearClamp : register(s0);

cbuffer Params : register(b0)
{
    float2 ViewportSize;   // пиксели выхода
    float  VignetteAmount; // 0..1, дефолт 0.35
    float  SharpenAmount;  // 0..1, дефолт 0.25 (помогает на RTX 3050 после DLSS Quality)
    float  Gamma;          // 2.2
    float  Exposure;       // 1.0 = без изменения
    float2 _pad;
};

struct PSInput
{
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

float3 TonemapACES(float3 x)
{
    // упрощённый ACES-подобный тонмап (Narkowicz)
    const float a = 2.51, b = 0.03, c = 2.43, d = 0.59, e = 0.14;
    return saturate((x * (a * x + b)) / (x * (c * x + d) + e));
}

float4 PSMain(PSInput i) : SV_Target
{
    float2 uv = i.uv;
    float2 texel = 1.0 / ViewportSize;

    float3 col = InputTex.Sample(LinearClamp, uv).rgb;

    // микро-резкость: лёгкий unsharp-mask по кресту (дёшево, стабильно на 3050)
    if (SharpenAmount > 0.001)
    {
        float3 blur =
            InputTex.Sample(LinearClamp, uv + float2( texel.x, 0)).rgb +
            InputTex.Sample(LinearClamp, uv + float2(-texel.x, 0)).rgb +
            InputTex.Sample(LinearClamp, uv + float2(0,  texel.y)).rgb +
            InputTex.Sample(LinearClamp, uv + float2(0, -texel.y)).rgb;
        blur *= 0.25;
        col += (col - blur) * SharpenAmount;
    }

    col *= Exposure;
    col = TonemapACES(col);

    // виньетка — мягкая, по радиусу от центра
    float2 d = uv - 0.5;
    float r = dot(d, d) * 2.0;
    col *= 1.0 - VignetteAmount * r;

    // гамма
    col = pow(max(col, 0.0), 1.0 / Gamma);
    return float4(col, 1.0);
}
