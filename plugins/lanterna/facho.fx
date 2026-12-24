// Facho visivel no ar: soma, ao longo do olhar, a luz que a poeira espalha dentro do cone, so ate a superficie.
sampler2D Prof : register(s0);
float4 Lente : register(c0);      // meia largura, meia altura, distancia da vista, forca
float4 Dir_ : register(c1);
float4 Cima : register(c2);
float4 Frente : register(c3);
float4 Lamp : register(c4);       // posicao a partir do olho; w = alcance
float4 Eixo : register(c5);       // direcao; w = cos de fora
float4 Cor : register(c6);        // cor; w = cos de dentro
float4 Olho : register(c7);       // olho no mundo; w = tempo
#define N 28
float4 MainPS(float2 uv : TEXCOORD0, float2 px : VPOS) : COLOR0 {
    float z = dot(tex2Dlod(Prof, float4(uv, 0, 0)).rgb, float3(1.0f, 1.0f / 256.0f, 1.0f / 65536.0f)) * Lente.z;
    z = z < 0.05f ? 0.0f : z;     // arma em primeira pessoa: desenhada depois, cobre o facho
    float3 v = Frente.xyz + Dir_.xyz * ((uv.x * 2 - 1) * Lente.x) + Cima.xyz * ((1 - uv.y * 2) * Lente.y);
    float fim = min(z, 90.0f);
    float jit = frac(52.9829189f * frac(dot(px, float2(0.06711056f, 0.00583715f))));
    float s = 0, passo = 1.0f / N;
    [loop] for (int i = 0; i < N; i++) {
        float t = (i + jit) * passo;            // mais amostras perto, onde o facho nasce
        float d = t * t * t * fim, dd = 3 * t * t * passo * fim;
        float3 p = v * d - Lamp.xyz;
        float r2 = dot(p, p), r = sqrt(r2);
        float c = dot(p, Eixo.xyz) / max(r, 0.001f);
        float cone = smoothstep(Eixo.w, Cor.w, c);
        float3 w = (v * d + Olho.xyz) * 1.7f + float3(0.13f, 0.09f, 0.05f) * Olho.w;
        float po = 0.88f + 0.12f * sin(w.x + sin(w.y * 1.3f)) * sin(w.z * 1.1f + w.y);
        s += cone * cone * po * dd * saturate(1 - r / Lamp.w) * smoothstep(0.1f, 1.6f, r) / (0.8f + r2);
        float nucleo = smoothstep(0.9914f, 0.9990f, c);          // feixe estreito, que vai longe
        s += nucleo * po * dd * saturate(1 - r / 100.0f) * smoothstep(0.5f, 4.0f, r) * 0.035f / (1 + 0.05f * r);
    }
    return float4(Cor.rgb * (s * Lente.w * length(v)), 0);
}

// Desenho da lente: aneis e manchas de uma lanterna de verdade, projetados do ombro sobre o que ela ilumina.
// Sai no intervalo 0..1 e a mistura faz 2 x cena x desenho: .5 nao muda nada.
float ruido(float2 p) { return frac(sin(dot(floor(p), float2(12.9898f, 78.233f))) * 43758.5453f); }
float macio(float2 p) {
    float2 i = floor(p), f = p - i; f = f * f * (3 - 2 * f);
    return lerp(lerp(ruido(i), ruido(i + float2(1, 0)), f.x), lerp(ruido(i + float2(0, 1)), ruido(i + 1), f.x), f.y);
}
float anel(float r, float c, float l) { float x = (r - c) / l; return exp(-x * x); }
float4 LentePS(float2 uv : TEXCOORD0) : COLOR0 {
    float z = dot(tex2Dlod(Prof, float4(uv, 0, 0)).rgb, float3(1.0f, 1.0f / 256.0f, 1.0f / 65536.0f)) * Lente.z;
    float3 v = Frente.xyz + Dir_.xyz * ((uv.x * 2 - 1) * Lente.x) + Cima.xyz * ((1 - uv.y * 2) * Lente.y);
    float3 p = v * z - Lamp.xyz;
    float d = max(length(p), 0.001f);
    float3 lx = normalize(cross(Eixo.xyz, float3(0, 0, 1))), ly = cross(lx, Eixo.xyz);
    float ao = dot(p, Eixo.xyz) / d;
    float2 q = float2(dot(p, lx), dot(p, ly)) / (max(ao, 0.05f) * d) / Cor.w;       // 1 = borda do cone
    float r = length(q), a = atan2(q.y, q.x);
    r += 0.012f * sin(a * 3 + 0.7f) + 0.007f * sin(a * 7 + 2.0f);                   // refletor nao e um circulo perfeito
    float g = 0.92f + 0.45f * anel(r, 0.0f, 0.13f) - 0.48f * anel(r, 0.235f, 0.045f) + 0.34f * anel(r, 0.325f, 0.032f)
            - 0.44f * anel(r, 0.415f, 0.045f) + 0.24f * anel(r, 0.50f, 0.028f) - 0.34f * anel(r, 0.585f, 0.045f)
            + 0.20f * anel(r, 0.67f, 0.024f) - 0.26f * anel(r, 0.755f, 0.05f) + 0.45f * anel(r, 0.865f, 0.045f);
    g += (macio(q * 7 + 3.1f) - 0.5f) * 0.20f + (macio(float2(a * 9, r * 2)) - 0.5f) * 0.10f * saturate(r * 3);   // sujeira e raios
    float peso = Olho.w * step(0.05f, z) * step(0.05f, ao) * smoothstep(1.02f, 0.93f, r) * saturate(1.3f - d / 100.0f);
    return float4(saturate(lerp(1.0f, max(g, 0.25f), peso) * 0.5f).xxx, 1);
}
