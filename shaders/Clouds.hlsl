// Clouds.hlsl -- CloudWorks volumetric clouds + atmospheric scattering, ported to Direct3D 9 (vs_3_0 / ps_3_0)
// for the chabar / r1-sol .asi. The noise, cloud profiles, ray march and scattering maths are the CloudWorks code
// (NoiseGenerator.hlsli, CW_AtmosphericScatteringFunctions.hlsli, CloudWorks.hlsli, CloudRendering.hlsl,
// AtmosphericScattering.hlsl). What changed for D3D9:
//   * the engine headers (Globals/GBuffer/GameMath) do not exist here: the few globals are plain constants below;
//     the view ray comes from inverse(View*Proj) instead of a G-buffer depth;
//   * ps_3_0 cannot index a static struct array, so the 3 profiles are built by MakeProfile(i);
//   * every loop has a constant bound + [loop] (ps_3_0), CLOUD_RM_STEPS / SHADOW_STEPS come from chabar.ini;
//   * uninitialised accumulators are zeroed;
//   * output is tone mapped (the original is HDR, SA's back buffer is not).
// Entry points: QuadVS (vs_3_0), CloudsPS (ps_3_0, low-res pass), CompositePS (ps_3_0, full-res pass).

#ifndef CLOUD_RM_STEPS
#define CLOUD_RM_STEPS 64
#endif
#ifndef SHADOW_STEPS
#define SHADOW_STEPS 4
#endif
#ifndef SKY_PASS
#define SKY_PASS 0
#endif

// ---------------------------------------------------------------------------------------------------------------
// Constants written by Clouds.cpp (explicit registers: no constant table needed on the C++ side)
// ---------------------------------------------------------------------------------------------------------------
float4 InvVP0   : register(c0);   // rows of inverse(View * Projection), D3D row-vector convention
float4 InvVP1   : register(c1);
float4 InvVP2   : register(c2);
float4 InvVP3   : register(c3);
float4 CamPos   : register(c4);   // xyz world position of the camera
float4 SunDirIn : register(c5);   // xyz unit vector towards the sun (z up)
float4 SunColIn : register(c6);   // rgb sun colour multiplier
float4 Params0  : register(c7);   // x Time (s, wrapped), y CloudSpeed, z CloudStartHeight, w CloudEndHeight
float4 Coverage : register(c8);   // xyz coverage of the bottom / mid / high layer (0..1)
float4 Params1  : register(c9);   // x atmosphere density (0..1), y mist (0..1), z exposure, w time-lapse flag

sampler2D samRT : register(s0);

#define Time              (Params0.x)
#define CloudSpeed        (Params0.y)
#define CloudStartHeight  (Params0.z)
#define CloudEndHeight    (Params0.w)
#define ATM_DENSE         (Params1.x * 7.0f)
#define MIST              (Params1.y)

// ---------------------------------------------------------------------------------------------------------------
// NoiseGenerator.hlsli
// ---------------------------------------------------------------------------------------------------------------
static const float randomSeed = 1618.03398875;

float hash(float n) {
    return frac(sin(n / 1873.1873) * randomSeed);
}

float noise2d(float3 p) {
    float3 fr = floor(p);
    float3 ft = frac(p);

    float n  = 1153.0 * fr.x + 2381.0 * fr.y + p.z;
    float nr = n + 1153.0;
    float nd = n + 2381.0;
    float no = nr + 2381.0;

    float v  = hash(n);
    float vr = hash(nr);
    float vd = hash(nd);
    float vo = hash(no);

    return ((v * (1.0 - ft.x) + vr * (ft.x)) * (1.0 - ft.y) + (vd * (1.0 - ft.x) + vo * ft.x) * ft.y);
}

float noise3d(float3 p) {
    float3 fr = floor(p);
    float3 ft = frac(p);

    float n  = 1153.0 * fr.x + 2381.0 * fr.y + fr.z;
    float nr = n + 1153.0;
    float nd = n + 2381.0;
    float no = nr + 2381.0;

    float v  = lerp(hash(n),  hash(n + 1.0),  ft.z);
    float vr = lerp(hash(nr), hash(nr + 1.0), ft.z);
    float vd = lerp(hash(nd), hash(nd + 1.0), ft.z);
    float vo = lerp(hash(no), hash(no + 1.0), ft.z);

    return lerp(lerp(v, vr, ft.x), lerp(vd, vo, ft.x), ft.y);
}

float map(float x, float a, float b, float c, float d) {
    return (x - b) / (a - b) * (c - d) + d;
}

float clampMap(float x, float a, float b, float c, float d) {
    return saturate((x - b) / (a - b)) * (c - d) + d;
}

// ---------------------------------------------------------------------------------------------------------------
// CW_AtmosphericScatteringFunctions.hlsli
// ---------------------------------------------------------------------------------------------------------------
float3 pow3(float3 v, float n)
{
    return float3(pow(v.x, n), pow(v.y, n), pow(v.z, n));
}

static const float atmosphereStep = 15.0;
static const float lightStep = 3.0;
static const float fix = 0.00001;

static const float3 sunLightStrength = 685.0 * float3(1.0, 0.96, 0.949);
static const float moonReflecticity = 0.125;
static const float starStrength = 0.25;
static const float LightingDecay = 300.0;

static const float rayleighStrength = 1.85;
static const float rayleighDecay = 900.0;
#define atmDensity (3.0 + ATM_DENSE)
static const float atmCondensitivity = 1.0;

static const float3 waveLengthFactor = float3(1785.0625, 850.3056, 410.0625);   // (6.5, 5.4, 4.5)^4
static const float3 scatteringFactor = waveLengthFactor / rayleighDecay;

#define mieStrength (0.125 + MIST * 0.1)
static const float mieDecay = 100.0;
#define fogDensity (0.25 + MIST)

static const float earthRadius = 6.421;
static const float groundHeight = 6.371;
static const float3 AtmOrigin = float3(0.0, 0.0, 6.371);

static const float4 earth = float4(0.0, 0.0, 0.0, 6.421);

static const float game2atm = 1000000.0;

float3 Game2Atm(float3 gamepos)
{
    return gamepos / game2atm + AtmOrigin;
}

float3 Game2Atm_Alt(float3 gamepos)
{
    return float3(0.0, 0.0, gamepos.z / game2atm) + AtmOrigin;
}

float4 sphereCast(float3 origin, float3 ray, float4 sphere, float stepN, out float3 begin)
{
    begin = origin;
    float3 p = origin - sphere.xyz;

    float r = length(p);
    float d = length(cross(p, ray));    //nearest distance from view-ray to the center

    if (d > sphere.w + fix) return float4(0.0, 0.0, 0.0, 0.0);    //early exit

    float sr = sqrt(sphere.w * sphere.w - d * d);    //radius of slicing circle
    float dr = -dot(p, ray);                         //distance from camera to the nearest point

    float3 pc = origin + ray * dr;
    float3 pf = pc + ray * sr;
    float3 pb = pc - ray * sr;

    float sl; //step length

    if (r > sphere.w) {
        begin = pb;
        sl = sr * 2.0 / stepN;
    }
    else {
        begin = origin;
        sl = length(pf - origin) / stepN;
    }
    return float4(ray * sl, sl);
}

float2 Density(float3 pos, float4 sphere, float strength, float condense)
{
    float r = groundHeight;
    float h = length(pos - sphere.xyz) - r;
    float ep = exp(-(sphere.w - r) * condense);

    float fog = fogDensity * (1.0 / (1200.0 * h + 0.5) - 0.04) / 1.96;

    if (h < 0.0)
        return float2(strength, fogDensity);

    return float2((exp(-h * condense) - ep) / (1.0 - ep) * strength, fog);
}

float3 rayleighScattering(float c)
{
    return (1.0 + c * c) * rayleighStrength / waveLengthFactor;
}

float MiePhase(float c)
{
    return 1.0f + 1.6f * exp(20.0f * (c - 1.0f));
}

float MieScattering(float c)
{
    return mieStrength * MiePhase(c);
}

float3 LightDecay(float densityR, float densityM)
{
    return exp(-densityR / scatteringFactor - densityM * mieDecay);
}

float3 SunLight(float3 light, float3 position, float3 lightDirection, float4 sphere)
{
    float3 smp;
    float4 sms = sphereCast(position, lightDirection, sphere, lightStep, smp);

    float2 dl = float2(0.0, 0.0);

    [loop] for (int j = 0; j < 3; j++)
    {
        smp += sms.xyz / 2.0;
        dl += Density(smp, sphere, atmDensity, atmCondensitivity) * sms.w;
        smp += sms.xyz / 2.0;
    }

    return light * LightDecay(dl.x, dl.y) / LightingDecay;
}

float3 LightSource(float3 SunDirection, out float3 SourceDir)
{
    if (SunDirection.z < -0.075)
    {
        SourceDir = -SunDirection;
        return sunLightStrength * moonReflecticity * smoothstep(-0.075, -0.105, SunDirection.z);
    }

    SourceDir = SunDirection;
    return sunLightStrength * smoothstep(-0.075, -0.025, SunDirection.z) * SunColIn.rgb;
}

float3 AtmosphereScattering(float3 background, float3 marchPos, float4 marchStep, float3 ray, float3 lightStrength, float3 lightDirection, float strength, float4 sphere)
{
    float3 intensity = float3(0.0, 0.0, 0.0);

    float ang_cos = dot(ray, lightDirection);
    float mie = MieScattering(ang_cos);
    float3 raylei = rayleighScattering(ang_cos);

    if (marchStep.w > 0.015)
        marchStep /= marchStep.w / 0.015;

    float2 dv = float2(0.0, 0.0);
    [loop] for (int i = 0; i < 15; i++)
    {
        float3 smp;
        float4 sms = sphereCast(marchPos, lightDirection, sphere, lightStep, smp);
        float2 sampling = Density(marchPos, sphere, atmDensity, atmCondensitivity) * marchStep.w;

        dv += sampling / 2.0;

        float2 dl = dv;
        [loop] for (int j = 0; j < 3; j++)
        {
            smp += sms.xyz;
            dl += Density(smp, sphere, atmDensity, atmCondensitivity) * sms.w;
        }

        intensity += LightDecay(dl.x, dl.y) * (raylei * sampling.x + mie * sampling.y);

        dv += sampling / 2.0;

        //marching
        marchPos += marchStep.xyz;
    }

    return lightStrength * intensity * strength + background * LightDecay(dv.x, dv.y);
}

float3 atmosphere_scattering(float strength, float3 color, float3 camera, float3 ray, float distance, float3 SunDirection, float4 sphere)
{
    //fade-in and cut off
    if (distance < 200.0)
        return color;
    float fade = smoothstep(200.0, 300.0, distance);

    //additionally multiply the distance since the map scale is too small to be scattered.
    float4 marchStep = float4(0.0, 0.0, 0.0, 0.0);
    marchStep.w = 15.0 * distance / atmosphereStep / game2atm;
    marchStep.xyz = ray * marchStep.w;

    float3 lightDirection = float3(0.0, 0.0, 0.0);
    float3 lightStrength = LightSource(SunDirection, lightDirection);

    float3 scattered = AtmosphereScattering(color, Game2Atm_Alt(camera), marchStep, ray, lightStrength, lightDirection, 1.0, sphere);
    return lerp(color, scattered, fade);
}

#if SKY_PASS
float3 WorldToSpace(float3 ray, float3 SunDirection)
{
    float3 axis_x = normalize(float3(0.85, -2.0, 0.45));   //The rotation axis of the Earth
    float3 axis_z = cross(axis_x, SunDirection);
    float3 axis_y = cross(axis_z, axis_x);

    return normalize(float3(dot(axis_x, ray), dot(axis_y, ray), dot(axis_z, ray)));
}

float3 StarSky(float strength, float density, float curve, float3 ray)
{
    float3 star_ray = ray * density;

    float x = noise3d(star_ray + float3(250.1654, 161.15, 200.5556));
    float y = noise3d(star_ray + float3(12.04645, 20.012631, 300.4580));
    float z = noise3d(star_ray - float3(100.234, -20.0156, 3000.0912));

    star_ray = 2.0 * float3(x, y, z) - 1.0;

    return pow(saturate(dot(star_ray, ray)), curve) * strength * 2.0f;
}

float3 OutterSpace(float3 ray, float3 SunDirection)
{
    float3 res = float3(0.0, 0.0, 0.0);

    float ang_cos = dot(ray, SunDirection);

    //The sun
    if (ang_cos > 0.9999) {
        res += 0.1 * sunLightStrength * smoothstep(0.9999, 0.99995, ang_cos);
    }
    //The moon
    else if (ang_cos < -0.99978) {
        res += 0.03 * moonReflecticity * sunLightStrength * smoothstep(-0.99978, -0.99985, ang_cos);
    }
    //Stars
    else {
        res += StarSky(starStrength, 300.0, 6.0, WorldToSpace(ray, SunDirection)) * smoothstep(0.05, -0.1, SunDirection.z);
    }

    return res;
}

float3 BlueHour(float3 sunDirection, float3 ray, float3 camera)
{
    float strength = smoothstep(0.1, 0.0, sunDirection.z) * smoothstep(-0.25, 0.0, sunDirection.z);
    strength *= (pow((ray.z + 1.0) / 2.0, 3.0) * 0.5 + 0.25 * dot(ray, sunDirection) + 0.75);
    strength *= saturate(1.0 - camera.z / 10000.0);
    strength *= smoothstep(-0.5, 0.0, ray.z);

    return float3(0.07, 0.12, 0.16) * saturate(strength);
}

float3 Sky(float3 background, float3 camera, float3 ray, float3 SunDirection, float4 sphere)
{
    float3 marchPos;
    float4 marchStep = sphereCast(camera, ray, sphere, atmosphereStep, marchPos);

    if (marchStep.w == 0.0) return background;

    float strength = 1.0;
    float3 ground;
    if (sphereCast(camera, ray, float4(0.0, 0.0, 0.0, groundHeight - 0.00075), atmosphereStep, ground).w > 0.0)
    {
        if (length(ground - marchPos) > 0.0 && dot(ground - marchPos, ray) > 0.0)
        {
            marchStep.xyz = (ground - marchPos) / atmosphereStep;
            marchStep.w = length(marchStep.xyz);
            background = float3(0.0, 0.0, 0.0);
        }
    }

    float3 lightDirection = float3(0.0, 0.0, 0.0);
    float3 lightStrength = LightSource(SunDirection, lightDirection);

    float3 blueFix = BlueHour(SunDirection, ray, camera);

    return AtmosphereScattering(background, marchPos, marchStep, ray, lightStrength, lightDirection, strength, sphere) + blueFix;
}
#endif

// ---------------------------------------------------------------------------------------------------------------
// CloudWorks.hlsli
// ---------------------------------------------------------------------------------------------------------------
static float gTime = 0.0;     // "time" of the original, set once per pixel in CloudsPS

//=================Time flow========================
float gameTime()
{
    float t = 0.0;

    //This is for the effect of time-lapse (clouds follow the sun's angle).
    if (Params1.w > 0.5)
    {
        float3 axis_x = normalize(float3(0.85, -2.0, 0.45));
        float3 axis_z = cross(axis_x, float3(1.0, 0.0, 0.0));
        float3 axis_y = cross(axis_z, axis_x);

        float3 yz = normalize(float3(0.0, dot(SunDirIn.xyz, axis_y), dot(SunDirIn.xyz, axis_z)));

        t -= atan2(yz.y, yz.z) * 10000.0;
    }

    t += CloudStartHeight * 100.0f + CloudEndHeight;   //for controlling

    t += Time * CloudSpeed / 100.0f;                    //the time flow independent to the time of day

    return t;
}

//=================Structs========================
struct CloudProfile
{
    float4 march;       //min length, max length, multiplicand, max step

    float2 cutoff;      // density cut, transparency cut

    float2 volumeBox;   //top, bottom
    float4 shape;       //top, mid, bot, thickness

    float brightness;
    float3 range;       //total, top, bottom
    float2 solidness;   //top, bottom

    float2 densityChunk;    //dens A,B

    float4 shadow;      //step length, detail strength, expanding, strength
    float4 distortion;  //max angle, strength, bump strength, small bump strength

    float fade;

    float3 densityDetail;   //dens C,D,E

    float3 scaleChunk;      //scale A,B, vertical stretch
    float3 scaleDetail;     //scale C,D,E
    float3 cloudShift;

    float3 offsetA;
    float3 offsetB;
    float3 offsetC;
    float3 offsetD;
};

struct CloudBaseColor
{
    float3 BaseColor;
    float3 BaseColor_Day;
    float3 BaseColor_Sunset;
};

//=================Cloud settings========================
// ps_3_0 cannot index a static array of structs, so the three profiles are returned by index.
// CloudRandomness() of the original (a slow per-layer coverage wobble) is folded in at the end.
CloudProfile MakeProfile(int idx)
{
    CloudProfile p;
    float3 cov = Coverage.xyz;
    float t = gTime;

    if (idx == 0)
    {
        //Bottom clouds
        p.march = float4(5.0, 80.0, 8.0, 200.0);
        p.cutoff = float2(0.0, 0.2);
        p.volumeBox = float2(700.0, 300.0);
        p.shape = float4(700.0, 450.0, 0.0, 0.0);
        p.brightness = 0.5;
        p.range = float3(0.9 + cov.x * 0.16, 0.1, 0.2 + cov.x * 0.4);
        p.solidness = float2(5.0, 0.0) * cov.x;
        p.densityChunk = float2(0.3, 0.5);
        p.shadow = float4(60.0, 1.75, 0.1, 0.03);
        p.distortion = float4(1.6, 60.0, 8.0, 16.0);
        p.fade = 6000.0;
        p.densityDetail = float3(0.3, 0.2, 0.6);
        p.scaleChunk = float3(0.0008, 0.005, 1.0);
        p.scaleDetail = float3(0.02, 0.04, 0.1);
        p.cloudShift = float3(-0.5, 0.0, 0.0);
        p.offsetA = float3(1.8, -1.0, 0.0) * -t;
        p.offsetB = float3(2.0, 0.2, 0.0) * -t;
        p.offsetC = float3(3.0, 0.0, 0.5) * -t;
        p.offsetD = float3(3.5, 0.0, -0.1) * -t;
    }
    else if (idx == 1)
    {
        //Mid clouds
        p.march = float4(12.0, 70.0, 8.0, 150.0);
        p.cutoff = float2(0.0, 0.2);
        p.volumeBox = float2(1900.0, 1500.0);
        p.shape = float4(2100.0, 1650.0, 0.0, 0.0);
        p.brightness = 0.5;
        p.range = float3(0.85 + cov.y * 0.78, 0.0, 0.3 + cov.y * 0.16);
        p.solidness = float2(0.35, 0.1) * cov.y;
        p.densityChunk = float2(0.25, 0.6);
        p.shadow = float4(30.0, 1.0, 0.15, 0.1);
        p.distortion = float4(6.0, 50.0, 100.0, 50.0);
        p.fade = 20000.0;
        p.densityDetail = float3(0.5, 0.25, 0.5);
        p.scaleChunk = float3(0.0008, 0.004, 1.5);
        p.scaleDetail = float3(0.0142857, 0.0285714, 0.08);
        p.cloudShift = float3(0.0, 0.0, 0.0);
        p.offsetA = float3(1.5, -1.2, 0.0) * -t;
        p.offsetB = float3(1.9, 0.5, 0.0) * -t;
        p.offsetC = float3(2.5, 0.0, 0.5) * -t;
        p.offsetD = float3(3.0, 0.1, -0.1) * -t;
    }
    else
    {
        //High clouds
        p.march = float4(5.0, 75.0, 500.0, 50.0);
        p.cutoff = float2(0.0, 0.2);
        p.volumeBox = float2(3600.0, 3500.0);
        p.shape = float4(3800.0, 3520.0, 3450.0, 0.0);
        p.brightness = 0.5;
        p.range = float3(1.0 + cov.z * 0.9, 0.2, 0.35);
        p.solidness = float2(0.25, 0.0);
        p.densityChunk = float2(0.4, 0.3);
        p.shadow = float4(50.0, 1.5, 0.02, 0.1);
        p.distortion = float4(2.5, 15000.0, 0.0, 0.0);
        p.fade = 2000000.0;
        p.densityDetail = float3(0.2, 0.1, 0.6);
        p.scaleChunk = float3(0.00016, 0.0008, 1.5);
        p.scaleDetail = float3(0.004, 0.006667, 0.02);
        p.cloudShift = float3(0.0, 0.0, 0.0);
        p.offsetA = float3(1.3, -1.8, 0.0) * -t;
        p.offsetB = float3(1.6, 0.8, 0.0) * -t;
        p.offsetC = float3(2.5, 0.2, 0.5) * -t;
        p.offsetD = float3(3.0, 0.1, -0.1) * -t;
    }

    //CloudRandomness(): slow wobble of the total range
    float3 rseed = float3(p.shape.x, p.volumeBox.y, t / 2000.0);
    float rand_grow = noise3d(rseed) * 0.45 + 0.65;
    float c = (idx == 0) ? cov.x : ((idx == 1) ? cov.y : cov.z);
    p.range.x *= rand_grow * (1.0 - c) + c;

    return p;
}

CloudBaseColor MakeBaseColor(float3 SunDir)
{
    CloudBaseColor b;
    b.BaseColor        = float3(0.01, 0.015, 0.025);
    b.BaseColor_Day    = float3(0.27, 0.32, 0.4);
    b.BaseColor_Sunset = float3(0.1647, 0.19608, 0.22745);

    //CloudColorVarying()
    float isNight = smoothstep(0.3, 0.1, SunDir.z);
    float isDay = smoothstep(-0.03, 0.05, SunDir.z);
    float isSunSet = isNight * isDay;

    b.BaseColor += lerp(b.BaseColor_Day, b.BaseColor_Sunset, isSunSet) * isDay;
    return b;
}

//=================Functions=======================
float3 PosOnPlane(float3 origin, float3 direction, float h, out float dist) {
    dist = (h - origin.z) / direction.z;
    return origin + direction * dist;
}

//generate parameters
float4 CloudShape(float z, float4 shape, float3 range) {
    float soft = map(z, shape.y, shape.x, range.z, range.y); //range of the soft part

    return float4(
        smoothstep(shape.z, lerp(shape.y, shape.z, shape.w), z) * smoothstep(shape.x, lerp(shape.y, shape.x, shape.w), z),    //shape factor
        range.x + soft,
        range.x - soft,
        soft);
}

float3 Distortion(float lump, float4 distortion)
{
    return float3(cos(lump * distortion.x) * distortion.y, 0.0, -lump * distortion.z);
}

//large chunk for the distribution of clouds.
float Chunk(float3 pos, float2 density, float3 scale, float3 cloud_shift, float3 offsetA, float3 offsetB, float cs) {

    pos.z /= scale.z;
    pos += cloud_shift * pos.z;

    float3 pA = (pos + offsetA) * scale.x;
    float3 pB = (pos + offsetB) * scale.y;

    float dens_a = noise3d(pA) * (noise3d(pB) * density.y + density.x) * cs;

    return dens_a;
}

//Detail noise for clouds
float DetailA(float3 pos, float3 density, float3 scale, float3 offsetC, float3 distortion) {

    return density.x * noise3d((pos + offsetC + distortion) * scale.x);
}

float DetailB(float lump_density, float3 pos, float3 density, float3 scale, float4 distortionParm, float3 offsetC, float3 offsetD, float cs) {

    float3 d = Distortion(lump_density, distortionParm);

    float3 pD = pos + offsetD;

    float dens = DetailA(pos, density, scale, offsetC, d);

    d.z -= dens * distortionParm.w;

    dens += density.y * (noise3d((pD + d / 3.0) * scale.y));
    dens += dens * density.z * noise3d((pD + d * 8.0) * scale.z);

    return dens;
}

float DensityField(float lump, float detail)
{
    return lump * detail + lump;
}

float GetDensity(float density_field, float height, float low, float high, float2 volumeBox, float2 solidness)
{
    return clampMap(density_field, low, high, 0.0, clampMap(height, volumeBox.y, volumeBox.x, solidness.y, solidness.x));
}

float ShadowMarching(float dens, float3 p, float2 densityChunk, float3 densityDetail, float3 scaleChunk, float3 scaleDetail, float3 shift, float4 profile, float3 dens_thres, float3 offsetA, float3 offsetB, float3 offsetC, float3 SunDirection, float4 shadow, float2 volumeBox, float2 solidness, float4 distortionParm) {

    //exit for low density
    if (dens <= 0.025) return dens * shadow.x;  //return a approx. value

    float threshold = 2.0 / shadow.w / shadow.x;

    float d = 0.0;
    float3 stepV = SunDirection.xyz * shadow.x;

    //sampling
    [loop] for (int i = 0; i < SHADOW_STEPS; i++)
    {
        if (!(d < threshold && p.z < volumeBox.x && p.z > volumeBox.y)) break;

        p += stepV;

        float4 cs = CloudShape(p.z, profile, dens_thres);
        float d1 = Chunk(p, densityChunk, scaleChunk, shift, offsetA, offsetB, cs.x);

        float3 displace = Distortion(d1, distortionParm);
        float d2 = DetailA(p, densityDetail, scaleDetail, offsetC, displace) * shadow.y;
        d += GetDensity(DensityField(d1, d2), p.z, cs.z - shadow.z, cs.y, volumeBox, solidness);
    }
    return d * shadow.w * shadow.x;
}

float4 CloudAtRay(CloudProfile a, CloudBaseColor b, float3 cam_dir, float3 cam_pos, float3 light, float3 lightDirection, inout float dist) {

    float4 d = float4(0.0, 0.0, 0.0, a.march.y); //distance, approx. distance, gap, the last march step

    float3 p = PosOnPlane(cam_pos, cam_dir, clamp(cam_pos.z, a.volumeBox.y + 0.001, a.volumeBox.x - 0.001), d.x);
    d.y = d.x;

    if (d.x >= 0.0 && dist > d.x) {

        a.range.x = 1.0f / a.range.x;

        float3 fx = float3(0.0, 0.0, 1.0); //brightness, cumulative density, transparency

        float last_sample = 0.0;
        float pdf = 0.0;

        [loop] for (int i = 0; i < CLOUD_RM_STEPS; i++) {

            if (!(fx.z > 0.0 && p.z <= a.volumeBox.x && p.z >= a.volumeBox.y && (float)i < a.march.w && d.x - d.w < dist && d.x < a.fade)) break;

            float3 cs = CloudShape(p.z, a.shape, a.range).xyz;

            float d1 = Chunk(p, a.densityChunk, a.scaleChunk, a.cloudShift, a.offsetA, a.offsetB, cs.x);
            float d2 = DetailB(d1, p, a.densityDetail, a.scaleDetail, a.distortion, a.offsetC, a.offsetD, cs.x);
            float df = DensityField(d1, d2);

            if (df > cs.z)
            {
                float dens = GetDensity(df, p.z, cs.z, cs.y, a.volumeBox, a.solidness);
                float c_dens = (dens + last_sample) * a.march.x / 2.0f;

                last_sample = dens;

                //fade into near objects
                if (d.x >= dist)
                    c_dens *= d.z / d.w;

                if (c_dens > 0.0f)
                    d.y = d.y * (1.0 - fx.z) + fx.z * d.x;

                fx.y += c_dens;
                fx.z = (exp(-fx.y) - a.cutoff.y) / (1.0f - a.cutoff.y);
                d.z = dist - d.x;

                //lighting strength
                float dens_light = 0.0;
                if (fx.y < 2.3)
                {
                    dens_light = ShadowMarching(c_dens, p, a.densityChunk, a.densityDetail, a.scaleChunk, a.scaleDetail, a.cloudShift, a.shape, a.range, a.offsetA, a.offsetB, a.offsetC, lightDirection, a.shadow, a.volumeBox, a.solidness, a.distortion);
                    fx.x += c_dens * exp((-dens_light - fx.y));
                }
            }

            //dynamic step length
            d.w = clampMap(2.0 * df - pdf, cs.z * 0.85, a.cutoff.x, a.march.x, a.march.y);
            d.w *= clampMap(d.x, 0.0, a.fade, 1.0, a.march.z);
            d.w += noise2d(p + Time) * a.march.x;
            pdf = df;

            //marching
            p += cam_dir * d.w;
            d.x += d.w;
        }

        if (fx.z < 1.0) {
            fx = saturate(fx);

            float suncross = dot(lightDirection, cam_dir);

            float3 z_pos = float3(0.0, 0.0, cam_pos.z);
            float3 sun_samp_pos = Game2Atm(z_pos + cam_dir * d.y);
            float3 my_cam_pos = Game2Atm(z_pos);

            float3 c_bright = SunLight(light, sun_samp_pos, lightDirection, earth) * a.brightness;

            //Mie scattering
            float3 C = c_bright * fx.x * MiePhase(suncross) + b.BaseColor * (1.0 - fx.z);
            C = atmosphere_scattering((1.0 - fx.z), C, my_cam_pos, cam_dir, d.y / game2atm, lightDirection, earth);

            //calculate the depth for merging
            dist = dist * fx.z + d.y * (1.0 - fx.z);

            return float4(C, fx.z);
        }
    }
    return float4(0.0, 0.0, 0.0, 1.0);
}

// Which profile is marched in which pass depends on the camera altitude (as in RenderClouds of the original).
int LayerAt(int k, float camZ)
{
    if (camZ > 3500.0) { return (k == 0) ? 2 : ((k == 1) ? 1 : 0); }
    if (camZ > 1500.0) { return (k == 0) ? 1 : ((k == 1) ? 0 : 2); }
    return k;
}

float4 RenderClouds(float3 ViewDir, float3 ViewPos, float3 sunDir, float dist)
{
    CloudBaseColor bc = MakeBaseColor(sunDir);

    float3 lightDir = float3(0.0, 0.0, 0.0);
    float3 light = LightSource(sunDir, lightDir);

    float4 clouds = float4(0.0, 0.0, 0.0, 1.0);

    [loop] for (int k = 0; k < 3; k++)
    {
        int idx = LayerAt(k, ViewPos.z);
        CloudProfile prof = MakeProfile(idx);
        float4 c = CloudAtRay(prof, bc, ViewDir, ViewPos, light, lightDir, dist);
        clouds.rgb += c.rgb * clouds.w;
        clouds.w = clouds.w * c.w;
    }

    return clouds;
}

// ---------------------------------------------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------------------------------------------
struct VS_OUT
{
    float4 pos : POSITION;
    float2 ndc : TEXCOORD0;
};

// Full-screen quad in clip space, depth 1.0 (so the depth test passes on sky pixels only).
VS_OUT QuadVS(float3 p : POSITION)
{
    VS_OUT o;
    o.pos = float4(p.x, p.y, 1.0, 1.0);
    o.ndc = p.xy;
    return o;
}

float3 ToneMap(float3 c)
{
    return 1.0 - exp(-max(c, 0.0) * Params1.z);
}

// Low-resolution pass. Output: rgb = cloud colour (premultiplied), a = transmittance.
// With SKY_PASS the atmosphere sky is folded in (rgb = final sky, a = 0), so the composite pass replaces the stock sky.
float4 CloudsPS(float2 ndc : TEXCOORD0) : COLOR0
{
    gTime = gameTime();

    float4 a = InvVP0 * ndc.x + InvVP1 * ndc.y + InvVP3;                 // ndc z = 0 (near)
    float4 b = InvVP0 * ndc.x + InvVP1 * ndc.y + InvVP2 + InvVP3;        // ndc z = 1 (far)
    float3 pa = a.xyz / a.w;
    float3 pb = b.xyz / b.w;

    float3 ViewPos = CamPos.xyz;
    float3 ViewDir = normalize(pb - pa);
    float3 LightDir = normalize(SunDirIn.xyz);

    float4 clouds = RenderClouds(ViewDir, ViewPos, LightDir, 100000.0f);

#if SKY_PASS
    float3 sky = OutterSpace(ViewDir, LightDir);
    sky = Sky(sky, Game2Atm_Alt(ViewPos), ViewDir, LightDir, earth);
    return float4(ToneMap(clouds.rgb + sky * clouds.w), 0.0);
#else
    return float4(ToneMap(clouds.rgb), clouds.w);
#endif
}

// Full-resolution pass: bilinear upscale of the low-res target, blended as  src + dst * src.a  (ONE, SRCALPHA).
float4 CompositePS(float2 ndc : TEXCOORD0) : COLOR0
{
    float2 uv = float2(ndc.x * 0.5 + 0.5, 0.5 - ndc.y * 0.5);
    return tex2D(samRT, uv);
}
