cbuffer Object : register(b0) {
    row_major float4x4 worldViewProjection;
    float4 tint;
    float4 textureSize;
    float4 uvOffsetPrecision;
};
Texture2D<float4> image : register(t0);
SamplerState linearWrap : register(s0);
SamplerState remasteredWrap : register(s1);
struct Input {float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;float4 color:COLOR0;};
// Authored Gouraud color/opacity is screen-affine; only texture coordinates
// receive perspective correction. Correcting both changes large tilted planes.
struct Pixel {float4 position:SV_Position;float2 uv:TEXCOORD0;noperspective float4 color:COLOR0;};
Pixel vsMain(Input v) {
    Pixel p;p.position=mul(float4(v.position,1),worldViewProjection);
    p.uv=v.uv+uvOffsetPrecision.xy;
    // The authored material offsets normalized UVs, then truncates to its
    // fixed coordinate precision before interpolation (including negatives).
    if(uvOffsetPrecision.z>0)p.uv=trunc(p.uv*uvOffsetPrecision.z)/uvOffsetPrecision.z;
    p.color=textureSize.w<0?tint:v.color*tint;return p;
}
cbuffer Skeleton : register(b2) {row_major float4x4 jointWorld[256];};
struct SkinInput {
    float3 position:POSITION;float3 normal:NORMAL;float2 uv:TEXCOORD0;float4 color:COLOR0;
    uint4 joints:BLENDINDICES;float4 weights:BLENDWEIGHT;
};
Pixel vsSkin(SkinInput v) {
    float4 world=0;
    [unroll]for(uint i=0;i<4;++i)world+=mul(float4(v.position,1),jointWorld[v.joints[i]])*v.weights[i];
    Input rigid;rigid.position=world.xyz;rigid.normal=v.normal;rigid.uv=v.uv;rigid.color=v.color;
    return vsMain(rigid); // Object WVP is view-projection for a skinned draw.
}
// Immutable blend-shape deltas; only scalar weights change per draw.
struct MorphDelta {float3 position,normal;};
StructuredBuffer<MorphDelta> morphDeltas : register(t3);
cbuffer Morphs : register(b3) {uint4 morphInfo;float4 morphWeights[16];};
void morphVertex(uint vertex,inout float3 position,inout float3 normal) {
    [loop]for(uint shape=0;shape<morphInfo.x;++shape){
        float weight=morphWeights[shape/4][shape%4];
        if(weight!=0){MorphDelta delta=morphDeltas[shape*morphInfo.y+vertex];
            position+=delta.position*weight;
            float3 changed=normal+delta.normal*weight;
            if(dot(changed,changed)>1e-20)normal=normalize(changed);
        }
    }
}
Pixel vsMorph(Input v,uint vertex:SV_VertexID) {
    morphVertex(vertex,v.position,v.normal);return vsMain(v);
}
Pixel vsSkinMorph(SkinInput v,uint vertex:SV_VertexID) {
    morphVertex(vertex,v.position,v.normal);return vsSkin(v);
}
float4 surface(Pixel p) {
    if(textureSize.w<0)return p.color;
    float4 tex;
    [branch] if(textureSize.x>0&&textureSize.w>0){
        // Tighten the bilinear footprint only where an authored texel
        // covers several output pixels. A monotone curve avoids halos and
        // never pulls in colors from beyond the original 2x2 neighborhood.
        float2 dx=ddx(p.uv),dy=ddy(p.uv);
        float2 footprint=max(abs(dx),abs(dy))*textureSize.xy;
        float amount=.65*(1-smoothstep(.25,1,max(footprint.x,footprint.y)));
        float2 f=frac(p.uv*textureSize.xy-.5);
        float2 corrected=p.uv+(f*f*(3-2*f)-f)*amount/textureSize.xy;
        // Use the original gradients, not derivatives of the sharpening
        // curve, to prevent shimmering at grazing angles and mip crossings.
        tex=image.SampleGrad(remasteredWrap,corrected,dx,dy);
    }else tex=image.Sample(linearWrap,p.uv);
    // Extracted source alpha is 0..128. RGB remains ordinary RGBA8.
    tex.a=saturate(tex.a*textureSize.z);
    float4 color=tex*p.color;clip(color.a-0.0001);
    // Destination brightening: dst + dst * source alpha (map material 49).
    if(uvOffsetPrecision.w<0 && textureSize.x>0)color.rgb=color.aaa;
    return color;
}
float4 psMain(Pixel p):SV_Target {return saturate(surface(p));}

struct EffectOutput {float4 color:SV_Target0;float4 light:SV_Target1;};
EffectOutput psEmissive(Pixel p) {
    EffectOutput o;
    float4 base=surface(p);
    o.color=saturate(base);
    // Preserve the hue over unit intensity before the surface gets clamped.
    // Both targets are straight-alpha, including foreground occluders.
    float peak=max(base.r,max(base.g,base.b));
    float3 hue=saturate(base.rgb/max(peak,.001));
    if(uvOffsetPrecision.w>0){
        // Treat the bright part of a streak as a light source. Its weaker
        // channels roll off sooner, without raising the dim background rays.
        o.color.rgb=saturate(base.rgb*lerp(hue,1,.71));
    }
    float3 energy=hue*hue*smoothstep(.40,.96,peak)*uvOffsetPrecision.w;
    // Billboard bursts carry a separate, unanimated material color. Keep
    // that light in the hot core and diffuse halo while the fading edge
    // follows the particle's keyed tint. Excludes strips and mesh streaks.
    if(textureSize.x==0 && uvOffsetPrecision.z>0 && textureSize.w>=0){
        float3 source=uvOffsetPrecision.xyz;
        float3 lamp=source*source;
        float hot=smoothstep(.45,1.2,peak)*smoothstep(.08,.58,o.color.a);
        o.color.rgb=saturate(lerp(o.color.rgb,base.rgb*lamp+.45*lamp,hot));
        energy=lerp(energy,lamp*lamp,hot);
    }
    o.light=float4(energy,o.color.a);
    return o;
}
float4 psGlow(float4 position:SV_Position):SV_Target {
    float2 uv=position.xy/textureSize.xy;
    float2 axis=uvOffsetPrecision.x==0?float2(1,0):float2(0,textureSize.x/textureSize.y);
    float2 delta=axis*textureSize.z*.5;
    float3 rgb=image.SampleLevel(linearWrap,uv,0).rgb*.199676;
    const float weights[6]={.176213,.121109,.064825,.027023,.008773,.002219};
    [unroll] for(int i=1;i<=6;i++)
        rgb+=(image.SampleLevel(linearWrap,uv+delta*i,0).rgb+
              image.SampleLevel(linearWrap,uv-delta*i,0).rgb)*weights[i-1];
    if(uvOffsetPrecision.x!=0){
        float hot=max(rgb.r,max(rgb.g,rgb.b));
        rgb*=lerp(.53,1.36,smoothstep(.09,.62,hot));
    }
    return float4(rgb*textureSize.w,1);
}

Pixel vsCard(uint vertex:SV_VertexID) {
    const float2 corners[6]={float2(0,0),float2(1,0),float2(1,1),float2(0,0),float2(1,1),float2(0,1)};
    float2 corner=corners[vertex];
    if(textureSize.x<0)corner.x=1-corner.x;
    Pixel p;p.uv=lerp(uvOffsetPrecision.xy,uvOffsetPrecision.zw,corner);
    float4 lowerRight=float4(worldViewProjection[1].zw,textureSize.yw);
    p.color=corner.y?lerp(worldViewProjection[3],lowerRight,corner.x):lerp(tint,worldViewProjection[2],corner.x);
    p.color.a*=lerp(worldViewProjection[1].x,worldViewProjection[1].y,corner.x);
    float2 xy=lerp(worldViewProjection[0].xy,worldViewProjection[0].zw,corner);
    p.position=float4(xy.x*2-1,1-xy.y*2,0,1);return p;
}

float4 vsScreen(uint id:SV_VertexID):SV_Position {
    const float2 positions[3]={float2(-1,-1),float2(-1,3),float2(3,-1)};
    return float4(positions[id],0,1);
}
// Intersect the view ray with a world-locked floor below the terrain.
// Reflect the selected atlas cell at its seams and avoid neighboring tiles.
float4 psGround(float4 position:SV_Position):SV_Target {
    float2 ndc=position.xy/textureSize.xy*float2(2,-2)+float2(-1,1);
    clip(abs(ndc.x)-tint.w);
    float3 ray=mul(float4(ndc,0,1),worldViewProjection).xyz;
    if(uvOffsetPrecision.w>0){
        // Behind a cutaway room use a recessed, unlit wall surface.
        // Project by ray direction so a camera pan doesn't drag the wall.
        float2 coord=float2(atan2(ray.x,ray.z),atan2(ray.y,length(ray.xz)))*5;
        float2 wall=textureSize.zw+(abs(frac(coord)*2-1)-.5)*.116;
        return float4(image.SampleLevel(linearWrap,wall,0).rgb*tint.rgb*.34,1);
    }
    clip(ray.y-.001);
    float2 tile=uvOffsetPrecision.xy+ray.xz*(uvOffsetPrecision.z/ray.y);
    float2 uv=textureSize.zw+(abs(frac(tile*.5)*2-1)-.5)*.115;
    return float4(image.SampleLevel(linearWrap,uv,0).rgb*tint.rgb,1);
}
float4 psScreen(float4 position:SV_Position):SV_Target {
    if(textureSize.x<0)
        return float4(image.Load(int3(int2(position.xy-textureSize.zw),0)).rgb,tint.a);
    if(textureSize.x>0){uint w,h;image.GetDimensions(w,h);
        float3 color=(w==uint(textureSize.x)&&h==uint(textureSize.y))?image.Load(int3(int2(position.xy),0)).rgb:
            image.SampleLevel(linearWrap,position.xy/textureSize.xy,0).rgb;
        return float4(color,tint.a);}
    return tint;
}

// Native reconstruction of the transition's rolling zoom and additive
// exposure. Integrate from the immutable outgoing image, not the last
// presented frame: the effect must not grow faster on a high-refresh display.
// Downsample the active world only, before compositing full-resolution panels.
float4 psBackdrop(float4 position:SV_Position):SV_Target {
    float2 uv=position.xy/textureSize.xy;
    float lod=log2(max(1,textureSize.y/88));
    float2 d=.55*exp2(lod)/textureSize.xy;
    float3 soft=0;
    [unroll] for(int i=0;i<4;i++){
        float2 offset=float2(i&1?1:-1,i&2?1:-1);
        soft+=image.SampleLevel(linearWrap,uv+offset*d,lod).rgb;
    }
    return float4(lerp(image.SampleLevel(linearWrap,uv,0).rgb,soft*.25,textureSize.z),1);
}
float4 psSceneZoom(float4 position:SV_Position):SV_Target {
    float2 uv=position.xy/textureSize.xy;
    float t=textureSize.z,release=textureSize.w;
    float2 d=uv-.5;
    float r=saturate(length(d*float2(1.38,1))*1.3);
    float open=tint.z;
    float spread=(.26+.23*t)*open*(1-.89*smoothstep(0,1,release));
    uint width,height;image.GetDimensions(width,height);
    float footprint=length(d*float2(width,height))*spread/16;
    float lod=max(release*1.7,log2(max(1,footprint*.54)));
    float3 col=0;
    [unroll] for(int n=0;n<16;n++)
        col+=image.SampleLevel(linearWrap,uv-d*((n+.5)/16.0)*spread,lod).rgb;
    col/=16;
    float3 base=image.SampleLevel(linearWrap,uv,0).rgb;
    col=lerp(base,col,saturate(r*2.4+.38*t)*open);
    // Additive fan. Keep its geometric center fixed; only the sampled
    // illumination drifts. Weight highlights, not entire bright surfaces.
    float2 drift=uv+tint.xy*(.1/30.0)*(15*open+90*t);
    float3 light=image.SampleLevel(linearWrap,drift,6).rgb;
    float radial=saturate(1-length(d*float2(.81,.59))*(1+release));
    float a=lerp(lerp(64,27,t)*radial,lerp(8,56,radial),release)/128.0;
    // The old feedback buffer accumulated the bright texels across the
    // whole build and stayed exposed as the zoom pulled back. Approximate
    // that energy in a single pass so a high refresh rate cannot amplify it.
    float bright=smoothstep(.40,.84,col.r);
    // Highlight the arena floor and the central flash without bleaching
    // the figures throughout the zoom. The still retains the launch gain.
    float gain=bright*(.12+.36*t)+(.01+.075*t*t+.025*release)*(.5+radial);
    float3 hot=image.SampleLevel(linearWrap,uv,5).rgb;
    float focus=smoothstep(.21,.6,hot.r)*radial*radial;
    // Residual low frequencies survive the pullback even after the
    // directional streaks have collapsed. Use source-relative mip levels.
    float3 veil=image.SampleLevel(linearWrap,uv,log2(max(1.0,width/90.0))).rgb;
    col=lerp(col,veil,.26*release);
    float3 exposure=float3(1,.96,.46+.15*t*bright)*gain+
        light*a*(.15+.45*t+.35*release)+float3(1,.87,.38)*focus*(.55*t+.56*release);
    col+=open*exposure;
    return float4(col,tint.a);
}

// Native depth-aware lens pass. Scene color/depth remain resident; dialogue
// and menus are composited afterwards and never blurred. The source camera
// switches independently enable foreground blur and target auto-focus.
Texture2D<float> sceneDepth : register(t1);
float lensDistance(float depth) {
    // Main and fixed-overlay cameras may reserve different viewport Z bands.
    // Undo the main mapping before reconstructing its perspective distance.
    if(uvOffsetPrecision.w>0)depth=(depth-uvOffsetPrecision.z)/uvOffsetPrecision.w;
    return tint.x*tint.y/max(0.0001,tint.y-depth*(tint.y-tint.x));
}
// A silhouette is a discontinuity in optical depth. Normalize the kernel
// after rejection on BOTH sides of the edge; a foreground shoulder must not
// tint a distant face, nor should the sky shine through that shoulder.
float lensLayer(float z,float other) {
    return 1-smoothstep(.035,.14,abs(z-other)/max(.0001,min(z,other)));
}
float4 psLens(float4 position:SV_Position):SV_Target {
    int2 xy=int2(position.xy);float z=lensDistance(sceneDepth.Load(int3(xy,0)));
    float radius=min(4.0,abs(z-tint.z)/max(z,1)*4/max(tint.w,.5))*max(textureSize.w,1);
    if(z<tint.z&&textureSize.z==0)radius=0;
    float2 uv=position.xy/textureSize.xy;float4 color=image.SampleLevel(linearWrap,uv,0);
    if(radius<.25)return color;
    const float2 taps[8]={float2(1,0),float2(-1,0),float2(0,1),float2(0,-1),float2(.707,.707),float2(-.707,.707),float2(.707,-.707),float2(-.707,-.707)};
    float weight=1;
    [unroll]for(uint i=0;i<8;++i){float2 sampleUv=clamp(uv+taps[i]*radius/textureSize.xy,.5/textureSize.xy,1-.5/textureSize.xy);
        int2 sampleXY=clamp(int2(sampleUv*textureSize.xy),int2(0,0),int2(textureSize.xy)-1);
        float sampleZ=lensDistance(sceneDepth.Load(int3(sampleXY,0)));
        // Foreground geometry must not smear across a distant silhouette.
        float w=uvOffsetPrecision.x>0?lensLayer(z,sampleZ):(sampleZ<z*.9?.1:1);
        float4 tap=uvOffsetPrecision.x>0?image.Load(int3(sampleXY,0)):image.SampleLevel(linearWrap,sampleUv,0);
        color+=tap*w;weight+=w;}
    return color/weight;
}

// Opt-in native reconstruction from the original optical CoC (1cd2d0),
// reduced-image sampling policy (1cd350) and quantized Gaussian (1c7130).
// It is NOT the original five-layer depth-mask/GS destination-alpha pipeline.
// Native separable gathering keeps full-resolution scene/depth resident and
// uses the authored reduced-image texel scale without PS2 image resampling.
Texture2D<float4> opticalOriginal : register(t4);
// The source uses exp(-1.625*x*x/radius^2) at 128 horizontal samples.
// Preserve that circle of confusion in normalized image space. Sample at
// fixed fractions of sigma instead of constructing a 64-entry kernel on
// every supersampled pixel. The center stays at full raster resolution.
float4 psRemasteredLens(float4 position:SV_Position):SV_Target {
    int2 xy=int2(position.xy);
    float4 original=image.Load(int3(xy,0));
    float z=lensDistance(sceneDepth.Load(int3(xy,0))),f=uvOffsetPrecision.x;
    if(z<=f||tint.z<=f||(z<tint.z&&textureSize.z==0))return original;
    // Algebraic form avoids cancellation when focus and depth nearly agree.
    float farRadius=f*f*64/((tint.z-f)*3.5*tint.w);
    float radius=farRadius*abs(tint.z-z)/(z-f);
    float layerRadius=min(radius,12.);
    if (z>tint.z) {
        float limit=min(25.,farRadius);
        // Source mode 4 (1cc904..1ccb90) adds one depth split at 1.2,
        // another at 2.4, reaching thirds at 3.6. In reduced-image
        // units the two inner knots increase toward the far plane.
        float2 depthSplit=saturate((limit-float2(1.2,2.4))/1.2);
        float2 inner=limit*(1-float2(.5*depthSplit.x+depthSplit.y/6.,depthSplit.y/3.));
        // Instead of switching filters on an exact depth, transition
        // halfway across each adjacent interval (1ccb38..1ccb58).
        float2 span=max(float2(.0001,.0001),float2(inner.y,limit)-inner);
        float2 mix=saturate(2*(radius-inner)/span);
        layerRadius=lerp(lerp(inner.x,inner.y,mix.x),limit,mix.y);
    }
    float opacity=floor(128*saturate(radius/max(1.2,layerRadius))+.5)/128;
    if(opacity==0)return original;
    // Match the reconstructed footprint of the authored downsampled layer.
    // Variance in layer texels: box reduction 1/12, linear reconstruction 1/6.
    float layerScale=layerRadius<2.8?1:(layerRadius<3.93846154?128./91.:2);
    float kernel=max(layerRadius,.6+.5*layerRadius);
    float sigma=min(2.0,sqrt(kernel*kernel/3.25+.25*layerScale*layerScale));
    // A wider frustum adds scenery, not optical magnification. Use the
    // pixel width of the central authored frame, not the whole monitor.
    float stepPx=.65*sigma*textureSize.w*(640./128.);
    bool vertical=uvOffsetPrecision.y!=0;
    int2 axis=vertical?int2(0,1):int2(1,0);
    float coverageScale=(128./19)*farRadius/max(layerRadius,.001);
    float4 sum=original;float weight=1;
    static const float gaussian[4]={.809572,.429557,.149382,.034047};
    // Gate each of the two bilinear contributors separately. A depth
    // comparison on just the nearest texel can leak subpixel outlines.
    [unroll]for(int i=0;i<4;++i){
        float offset=(i+1)*stepPx;
        [unroll]for(int side=-1;side<=1;side+=2){
            [unroll]for(int j=0;j<2;++j){
                int2 sampleXY=clamp(xy+axis*side*(int(offset)+j),int2(0,0),int2(textureSize.xy)-1);
                float tapZ=lensDistance(sceneDepth.Load(int3(sampleXY,0)));
                // Two distant surfaces may share a blur layer. As the
                // nearer tap approaches focus, fall back to the depth stop.
                // 1c9150's cut-off is 19/128 of the layer CoC. Soften
                // over this interval rather than using a binary mask.
                float nearer=min(z,tapZ);
                float coverage=saturate((nearer-tint.z)/max(nearer-f,.001)*coverageScale);
                float w=gaussian[i]*(j==0?1-frac(offset):frac(offset))*max(coverage,lensLayer(z,tapZ));
                sum+=w*image.Load(int3(sampleXY,0));weight+=w;
            }
        }
    }
    float4 filtered=sum/weight;
    // At partial opacity a two-axis gather leaves (1-a)^2 of fine
    // detail; a single layer composite leaves 1-a. Restore part of
    // that difference from the resident sharp frame for small, distant
    // defocus. Fade the compensation over the reduced kernel's .6..1.2
    // interval. Full blur, the focus plane and foreground are unchanged.
    float4 composed=lerp(original,filtered,opacity);
    if(vertical&&z>tint.z&&opacity<1){
        float preserve=.5*(1-smoothstep(.6,1.2,layerRadius));
        composed=lerp(composed,opticalOriginal.Load(int3(xy,0)),opacity*(1-opacity)*preserve);
    }
    return composed;
}
float4 psOpticalLens(float4 position:SV_Position):SV_Target {
    int2 xy=int2(position.xy);float2 uv=position.xy/textureSize.xy;
    float4 original=opticalOriginal.Load(int3(xy,0));
    float z=lensDistance(sceneDepth.Load(int3(xy,0))),f=uvOffsetPrecision.x;
    if(z<=f||tint.z<=f||(z<tint.z&&textureSize.z==0))return original;
    float opticalRadius=abs(z*f/(z-f)-f*(1+f/(tint.z-f)))*(64/(3.5*tint.w));
    opticalRadius=min(opticalRadius,z<tint.z?12.0:25.0);
    float imageWidth=128,kernelRadius=opticalRadius,opacity=128;
    if(opticalRadius<1.2){float fraction=opticalRadius/1.2;opacity=floor(128*fraction+.5);kernelRadius=.6+.6*fraction;}
    else if(opticalRadius>=2.8){imageWidth=opticalRadius<3.9384615421295166?91:64;kernelRadius=imageWidth*opticalRadius/128;}
    if(opacity==0)return original;
    float weights[64];weights[0]=1;float sum=1;uint last=1;
    [loop]for(;last<63;++last){weights[last]=exp((-1.625/(kernelRadius*kernelRadius))*last*last);
        sum+=2*weights[last];if(weights[last]<1.0/5100)break;}
    uint firstSmall=0;
    [loop]for(;firstSmall<=last;++firstSmall){weights[firstSmall]/=sum;if(weights[firstSmall]<1.0/510)break;}
    if(firstSmall==last+1)--firstSmall;
    uint count=(firstSmall/2)*2;float compensation=1,previous=0;
    float stepPixels=textureSize.w*640./imageWidth;
    float2 direction=uvOffsetPrecision.y==0?float2(stepPixels/textureSize.x,0):float2(0,stepPixels/textureSize.y);
    float4 color=image.SampleLevel(linearWrap,uv,0);
    [loop]for(uint i=0;i<count;i+=2){
        float a=floor(128*weights[i+1]+.5),b=floor(128*weights[i+2]+.5),total=a+b;
        if(total==0)continue;
        if(i!=0)compensation*=128/(128-previous);
        float positive=floor(compensation*total+.5);compensation*=128/(128-positive);
        float negative=floor(compensation*total+.5);
        float offset=((i+1)*16+floor(16*b/total))/16;
        color=lerp(color,image.SampleLevel(linearWrap,uv+direction*offset,0),positive/128);
        color=lerp(color,image.SampleLevel(linearWrap,uv-direction*offset,0),negative/128);previous=negative;
    }
    return uvOffsetPrecision.y==0?color:lerp(original,color,opacity/128);
}

struct Birth {
    float4 positionTime,velocityLife,accelerationStep,color,colorVelocity;
    float4 phaseFrequency,amplitude,growth,shape,colorAcceleration;
    uint4 sprite;
    float4 scaleY;
};
StructuredBuffer<Birth> births : register(t1);
struct Sprite {float4 bounds,uv,timing;};
StructuredBuffer<Sprite> sprites : register(t2);
cbuffer ParticleCamera : register(b1) {
    row_major float4x4 particleViewProjection;
    float4 cameraRight,cameraUp,particleClock;
};
float3 sway(Birth b,float age) {
    float2 phase=b.phaseFrequency.xy+b.phaseFrequency.zw*age;
    return (b.amplitude.xyz+b.growth.xyz*age)*float3(cos(phase.x)*cos(phase.y),sin(phase.x),cos(phase.x)*sin(phase.y));
}
float colorTick(float initial,float velocity,float acceleration,float step,float n) {
    float delta=velocity*step*n+acceleration*step*step*n*(n-1)*0.5;
    if(velocity*acceleration<0){float pivot=ceil(-velocity/(acceleration*step));
        if(n>pivot){float peak=velocity*step*pivot+acceleration*step*step*pivot*(pivot-1)*0.5;
            return clamp(clamp(initial+peak,0,255)+delta-peak,0,255);}}
    return clamp(initial+delta,0,255);
}
Sprite spriteAt(Birth b,float age) {
    uint base=b.sprite.x,count=b.sprite.y;float period=sprites[base].timing.z;
    float offset=b.sprite.z?sprites[base+b.sprite.z-1].timing.y:0;
    float time=max(0,age)+offset;bool reverse=false;
    if(b.sprite.w==0)time=fmod(time,period);
    else if(b.sprite.w==1){time=fmod(time,2*period);reverse=time>=period;if(reverse)time=2*period-time;}
    else if(time>=period)return sprites[base+count-1];
    [loop] for(uint i=0;i<count;++i)if(reverse?time<=sprites[base+i].timing.y:time<sprites[base+i].timing.y)return sprites[base+i];
    return sprites[base+count-1];
}
Pixel vsParticle(uint vertex:SV_VertexID,uint instance:SV_InstanceID) {
    // StartInstanceLocation offsets IA data, not SV_InstanceID. Explicit base
    // is necessary when sorted translucent particles use individual draws.
    Birth b=births[uint(textureSize.w)+instance];float age=particleClock.x-b.positionTime.w;
    Sprite sprite=spriteAt(b,age);
    float steps=max(0,age/b.accelerationStep.w),whole=floor(steps),fraction=steps-whole;
    float accelerationTime=b.accelerationStep.w*b.accelerationStep.w*(whole*(whole-1)*0.5+whole*fraction);
    float3 center=b.positionTime.xyz+b.velocityLife.xyz*age+b.accelerationStep.xyz*accelerationTime+sway(b,age)-sway(b,0);
    float angle=b.shape.x+b.shape.y*age,scale=b.shape.z+b.shape.w*age;
    const float2 corners[6]={float2(0,0),float2(1,0),float2(1,1),float2(0,0),float2(1,1),float2(0,1)};
    float2 corner=corners[vertex];float2 local=lerp(sprite.bounds.xy,sprite.bounds.zw,corner)*float2(scale,b.scaleY.z!=0?b.scaleY.x+b.scaleY.y*age:scale);
    float sine,cosine;sincos(angle,sine,cosine);
    float2 rotated=float2(local.x*cosine-local.y*sine,local.x*sine+local.y*cosine);
    Pixel p;p.position=mul(float4(center+cameraRight.xyz*rotated.x-cameraUp.xyz*rotated.y,1),particleViewProjection);
    p.uv=lerp(sprite.uv.xy,sprite.uv.zw,corner);
    [unroll] for(uint k=0;k<4;++k){float a=colorTick(b.color[k],b.colorVelocity[k],b.colorAcceleration[k],b.accelerationStep.w,whole);
        float z=colorTick(b.color[k],b.colorVelocity[k],b.colorAcceleration[k],b.accelerationStep.w,whole+1);
        p.color[k]=lerp(a,z,fraction)/128*tint[k];}
    if(age<0||age>=b.velocityLife.w)p.color.a=0;
    return p;
}

// Primitive4 trails use an authored history strip, not a rotated sprite.
// The admitted two-point history1 family retains its birth anchor. Immutable
// birth data and fixed-tick coefficients reconstruct both endpoints on GPU.
struct TrailBirth {float4 initialTail,tailColor,parameters;};
StructuredBuffer<TrailBirth> trails : register(t4);
float3 trailHead(Birth b,float age) {
    float steps=max(0,age/b.accelerationStep.w),whole=floor(steps),fraction=steps-whole;
    float accelerationTime=b.accelerationStep.w*b.accelerationStep.w*(whole*(whole-1)*.5+whole*fraction);
    return b.positionTime.xyz+b.velocityLife.xyz*age+b.accelerationStep.xyz*accelerationTime;
}
Pixel vsTrail(uint vertex:SV_VertexID,uint instance:SV_InstanceID) {
    uint index=uint(textureSize.w)+instance;Birth b=births[index];TrailBirth t=trails[index];
    float age=particleClock.x-b.positionTime.w,step=b.accelerationStep.w;
    float cursor=max(0,age/step),whole=floor(cursor),fraction=cursor-whole;
    float3 head=trailHead(b,age);
    float3 previousHead=t.initialTail.w==2?trailHead(b,max(0,age-step)):t.initialTail.xyz;
    float3 tail=head+t.parameters.x*(previousHead-head);
    float3 direction=head-tail;
    float2 viewDirection=float2(dot(direction,cameraRight.xyz),dot(direction,cameraUp.xyz));
    float lengthSquared=dot(viewDirection,viewDirection);
    float2 perpendicular=lengthSquared>1e-12?float2(viewDirection.y,-viewDirection.x)*rsqrt(lengthSquared):float2(0,0);
    // Original VU program7 0xa20..0xaa8 / 0xd80..0xe00 extrudes in view XY
    // and preserves each endpoint's depth. The sprite UVs span the strip.
    const float2 corners[6]={float2(0,0),float2(1,0),float2(1,1),float2(0,0),float2(1,1),float2(0,1)};
    float2 corner=corners[vertex];float3 center=lerp(head,tail,corner.y);
    float width=t.parameters.z;
    float3 offset=(cameraRight.xyz*perpendicular.x+cameraUp.xyz*perpendicular.y)*width*(1-2*corner.x);
    Pixel p;p.position=mul(float4(center+offset,1),particleViewProjection);
    Sprite sprite=spriteAt(b,age);p.uv=lerp(sprite.uv.xy,sprite.uv.zw,corner);
    float4 headColor,tailColor=t.tailColor;
    [unroll]for(uint k=0;k<4;++k){
        float current=colorTick(b.color[k],b.colorVelocity[k],b.colorAcceleration[k],step,whole);
        headColor[k]=lerp(current,colorTick(b.color[k],b.colorVelocity[k],b.colorAcceleration[k],step,whole+1),fraction);
        // 1 follows previous alpha, 2 previous RGBA, 3 keeps fixed RGBA.
        if((k==3&&t.parameters.w==1)||t.parameters.w==2){
            float previous=colorTick(b.color[k],b.colorVelocity[k],b.colorAcceleration[k],step,max(0,whole-1));
            float loss=k==3?t.parameters.y:0;
            tailColor[k]=lerp(max(0,previous-loss),max(0,current-loss),fraction);
        }
    }
    p.color=lerp(headColor,tailColor,corner.y)/128*tint;
    if(age<0||age>=b.velocityLife.w||t.initialTail.w==0||lengthSquared<=1e-12)p.color.a=0;
    return p;
}
