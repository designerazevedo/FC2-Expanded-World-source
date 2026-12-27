// Iluminacao global em tela: a luz que bate numa superficie rebate nas vizinhas (cor do chao nas paredes etc.).
// Passo 1 (meia resolucao): junta a luz das amostras em volta, pesada pelo angulo e pela distancia.
// Passo 2 (tela cheia): soma essa luz na cena, tingida pela cor da propria superficie.
sampler2D Cena : register(s0);      // cena ja iluminada (HDR), sem a arma
sampler2D Prof : register(s1);      // profundidade linear do motor: r + g/256 + b/65536 da distancia de visao
sampler2D Luz  : register(s2);      // resultado do passo 1
float4 c0 : register(c0);           // 1/W, 1/H (da textura lida), meiaLargura, meiaAltura (a 1 m)
float4 c1 : register(c1);           // distancia de visao, raio (m), forca, limite da luz de cada ponto
struct VS { float4 p : POSITION; float2 uv : TEXCOORD0; };
VS MainVS(float4 p : POSITION, float2 uv : TEXCOORD0) { VS o; o.p = p; o.uv = uv; return o; }
float Metros(float2 uv) { float3 t = tex2Dlod(Prof, float4(uv, 0, 0)).rgb; return dot(t, float3(1, 1.0 / 256, 1.0 / 65536)) * c1.x; }
float3 Posicao(float2 uv, float z) { return float3((uv.x * 2 - 1) * c0.z * z, (1 - uv.y * 2) * c0.w * z, z); }
float4 JuntarPS(float2 uv : TEXCOORD0, float2 vpos : VPOS) : COLOR {
    float z = Metros(uv);
    if (z >= c1.x * 0.98) return 0;                                     // ceu
    if (z <= 0.05) {                                                    // arma: recebe a luz media do que esta em volta
        float ang0 = 0.5;
        float3 s = 0; float k = 0;
        [unroll] for (int i = 0; i < 12; i++) {
            float a = ang0 + i * 2.39996, r = 0.06 + 0.16 * sqrt((i + 0.5) / 12.0);
            float2 q = saturate(uv + float2(cos(a), sin(a)) * r * float2(1, c0.z / c0.w));
            float zq = Metros(q);
            if (zq > 0.05 && zq < c1.x * 0.98) { s += tex2Dlod(Cena, float4(q, 0, 0)).rgb; k += 1; }
        }
        return float4(k > 0 ? s / k * 0.35 : 0, 1);
    }
    float3 p = Posicao(uv, z);
    float3 n = normalize(cross(ddy(p), ddx(p)));
    if (dot(n, p) > 0) n = -n;
    float raio = c1.y, rUv = raio / (z * 2 * c0.z);
    rUv = min(rUv, 0.12);
    // giro por pixel num padrao 4x4 fixo na tela (o desfoque do passo 2 cobre os 4x4): sem granulado e sem copias das luzes
    float2 c4 = fmod(floor(vpos), 4);
    float ang = (dot(c4, float2(1, 4)) + 0.5) * (6.2831853 / 16) * 7;
    float3 soma = 0; float peso = 0;
    [unroll] for (int i = 0; i < 16; i++) {
        float t = (i + 0.5) / 16.0, a = ang + i * 2.39996;
        float2 o = float2(cos(a), sin(a)) * rUv * sqrt(t);
        float2 q = uv + o * float2(1, c0.z / c0.w);
        if (any(q < 0) || any(q > 1)) continue;
        float zq = Metros(q);
        if (zq <= 0.05 || zq >= c1.x * 0.98) continue;
        float3 v = Posicao(q, zq) - p; float d = length(v);
        if (d < 0.01 || d > raio * 2) continue;
        float w = saturate(dot(n, v / d)) / (1 + (d * d) / (raio * raio));
        float3 cq = tex2Dlod(Cena, float4(q, 0, 0)).rgb;
        float lq = max(max(cq.r, cq.g), cq.b);
        cq *= min(1, c1.w / max(lq, 1e-4));   // c1.w = limite da luz (opcao do menu)                              // lampadas e reflexos fortes nao viram manchas
        soma += cq * w; peso += 1;
    }
    return float4(soma / 16.0, 1);
}
float4 SomarPS(float2 uv : TEXCOORD0) : COLOR {
    float z = Metros(uv);
    if (z <= 0.05 || z >= c1.x * 0.98) return 0;
    float2 px = c0.xy * 2;                                              // um pixel da meia resolucao
    float3 g = 0; float k = 0;                                          // desfoque 5x5 que respeita as bordas (profundidade)
    [unroll] for (int y = -2; y <= 2; y++) [unroll] for (int x = -2; x <= 2; x++) {
        float2 q = uv + px * float2(x, y) * 1.25;
        float zq = Metros(q), w = exp(-(x * x + y * y) * 0.25) / (1 + abs(zq - z) / (0.02 * z + 0.05) * 4);
        g += tex2D(Luz, q).rgb * w; k += w;
    }
    g /= k;
    float3 c = tex2D(Cena, uv).rgb;
    float m = max(max(c.r, c.g), c.b);
    float3 tinta = m > 0.0001 ? c / m : 1;                              // a cor da superficie, sem a forca da luz
    return float4(g * tinta * c1.z, 0);
}

// Fim da imagem (ja em 8 bits, antes da interface). s0 = copia da tela.
float4 c2 : register(c2);           // 1/W, 1/H, forca na arma, liga FXAA
float3 Tinta(float3 c) { float m = max(max(c.r, c.g), c.b); return m > 0.0001 ? c / m : 1; }
float4 ArmaPS(float2 uv : TEXCOORD0) : COLOR {
    float z = dot(tex2D(Prof, uv).rgb, float3(1, 1.0 / 256, 1.0 / 65536)) * c1.x;
    if (z > 0.05) return 0;
    float2 px = c2.xy * 2;
    float3 g = (tex2D(Luz, uv + px * float2(-1.5, -1.5)).rgb + tex2D(Luz, uv + px * float2(1.5, -1.5)).rgb +
                tex2D(Luz, uv + px * float2(-1.5, 1.5)).rgb + tex2D(Luz, uv + px * float2(1.5, 1.5)).rgb) * 0.25;
    float3 c = tex2D(Cena, uv).rgb;
    return float4(saturate(g) * Tinta(c) * c2.z, 0);
}
float Luma(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float4 FxaaPS(float2 uv : TEXCOORD0) : COLOR {
    float2 r = c2.xy;
    float3 cM = tex2D(Cena, uv).rgb;
    float lM = Luma(cM), lN = Luma(tex2D(Cena, uv + float2(0, -r.y)).rgb), lS = Luma(tex2D(Cena, uv + float2(0, r.y)).rgb);
    float lW = Luma(tex2D(Cena, uv + float2(-r.x, 0)).rgb), lE = Luma(tex2D(Cena, uv + float2(r.x, 0)).rgb);
    float lo = min(lM, min(min(lN, lS), min(lW, lE))), hi = max(lM, max(max(lN, lS), max(lW, lE))), faixa = hi - lo;
    if (faixa < max(0.0312, hi * 0.125)) return float4(cM, 1);
    float lNW = Luma(tex2D(Cena, uv + float2(-r.x, -r.y)).rgb), lNE = Luma(tex2D(Cena, uv + float2(r.x, -r.y)).rgb);
    float lSW = Luma(tex2D(Cena, uv + float2(-r.x, r.y)).rgb), lSE = Luma(tex2D(Cena, uv + float2(r.x, r.y)).rgb);
    float2 dir = float2(-((lNW + lNE) - (lSW + lSE)), (lNW + lSW) - (lNE + lSE));
    float red = max((lNW + lNE + lSW + lSE) * 0.03125, 0.0078125);
    dir = clamp(dir / (min(abs(dir.x), abs(dir.y)) + red), -8, 8) * r;
    float3 a = 0.5 * (tex2D(Cena, uv - dir / 6).rgb + tex2D(Cena, uv + dir / 6).rgb);
    float3 b = a * 0.5 + 0.25 * (tex2D(Cena, uv - dir * 0.5).rgb + tex2D(Cena, uv + dir * 0.5).rgb);
    float lB = Luma(b);
    return float4((lB < lo || lB > hi) ? a : b, 1);
}

// Roupa, pele e arma molhadas na chuva (so o que esta em primeiro plano: maos, mangas, arma). c2.w = quanto molhado.
float4 MolhadoPS(float2 uv : TEXCOORD0) : COLOR {
    float z = dot(tex2D(Prof, uv).rgb, float3(1, 1.0 / 256, 1.0 / 65536)) * c1.x;
    clip(0.05 - z);
    float w = c2.w;
    float3 c = tex2D(Cena, uv).rgb;
    float l = Luma(c);
    c = lerp(float3(l, l, l), c, 1 + 0.3 * w);                          // tecido molhado: cor mais funda
    c *= 1 - 0.32 * w;                                                  // e mais escuro
    float realce = saturate((l - 0.30) * 2.2);
    c += realce * realce * 0.30 * w * float3(0.92, 0.96, 1.0);          // brilho de agua nos realces
    return float4(saturate(c), 1);
}

// Nitidez adaptativa ao contraste (no estilo do CAS): realca mais onde a imagem e lisa, menos nas bordas fortes (sem halo branco). c2.z = forca.
float4 NitidezPS(float2 uv : TEXCOORD0) : COLOR {
    float2 r = c2.xy;
    float3 a = tex2D(Cena, uv + float2(0, -r.y)).rgb, b = tex2D(Cena, uv + float2(-r.x, 0)).rgb, c = tex2D(Cena, uv).rgb;
    float3 d = tex2D(Cena, uv + float2(r.x, 0)).rgb, e = tex2D(Cena, uv + float2(0, r.y)).rgb;
    float3 mn = min(c, min(min(a, b), min(d, e))), mx = max(c, max(max(a, b), max(d, e)));
    float3 amp = sqrt(saturate(min(mn, 1 - mx) / max(mx, 1e-4)));
    float3 w = -amp * lerp(0.125, 0.2, saturate(c2.z));
    float3 o = (c + (a + b + d + e) * w) / (1 + 4 * w);
    return float4(saturate(lerp(c, o, saturate(c2.z * 1.5))), 1);
}
