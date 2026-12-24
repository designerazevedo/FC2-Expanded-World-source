float4 M[3] : register(c0);       // predio -> mundo, ja relativo ao olho
float4 Dir_ : register(c3);       // w = 1/meia largura
float4 Cima : register(c4);       // w = 1/meia altura
float4 Frente : register(c5);     // w = tamanho de um pixel a 1 m
float4 V : register(c6);          // x = raio extra (halo), y,z = meio pixel, w = raio do tubo
struct S { float4 h : POSITION; float3 p : TEXCOORD0; float3 n : TEXCOORD1; float2 k : TEXCOORD2; };
S MainVS(float3 p : POSITION, float3 n : NORMAL) {
    S o; float4 q = float4(p, 1); float3 r = float3(dot(M[0], q), dot(M[1], q), dot(M[2], q)); o.n = float3(dot(M[0].xyz, n), dot(M[1].xyz, n), dot(M[2].xyz, n));
    float raio = V.w + V.x, minimo = max(raio, dot(r, Frente.xyz) * Frente.w * (V.x > 0 ? 3.0f : 0.8f));   // longe: nunca mais fino que um pixel, senao treme
    r += o.n * (minimo - V.w); o.p = r; o.k = float2(raio / minimo, dot(r, Frente.xyz));
    o.h = float4(dot(r, Dir_.xyz) * Dir_.w + V.y * o.k.y, dot(r, Cima.xyz) * Cima.w + V.z * o.k.y, 0.5f * o.k.y, o.k.y); return o;
}
sampler2D Prof : register(s0);
float4 Cor : register(c0);        // w = distancia da vista
float4 Miolo : register(c1);      // w = expoente
float4 Tela : register(c2);       // 1/largura, 1/altura
float4 MainPS(float3 p : TEXCOORD0, float3 n : TEXCOORD1, float2 k : TEXCOORD2, float2 px : VPOS) : COLOR0 {
    float z = dot(tex2Dlod(Prof, float4((px + 0.5f) * Tela.xy, 0, 0)).rgb, float3(1.0f, 1.0f / 256.0f, 1.0f / 65536.0f)) * Cor.w;
    float d = length(p), nv = dot(normalize(n), -p / d);
    clip(nv - 0.01f); clip(Tela.z + z + 0.05f + 0.002f * k.y - k.y);
    float f = pow(nv, Miolo.w);
    return float4((Cor.rgb * f + Miolo.rgb * f * f * f) * k.x * exp(-d / 450.0f), 0);
}
