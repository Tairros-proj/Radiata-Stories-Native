#include "depth_of_field.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace radiata::scene::dof {
namespace {
void require(bool condition,const char* message){if(!condition)throw std::runtime_error(message);}
bool positive(float x){return std::isfinite(x)&&x>0;}
int rounded(float x){return int(std::floor(x+.5f));}
}
float radius(const Optics& o,float z){
    require(positive(o.focalLength)&&positive(o.focusDistance)&&positive(o.aperture)&&
        positive(o.inverseFilmScale)&&o.renderWidth>0&&positive(z),"Invalid depth-of-field optics");
    require(z>o.focalLength&&o.focusDistance>o.focalLength,"Unsupported depth-of-field optical singularity");
    // 1cbf48..50 and1cd2d0..344. Keep source evaluation order explicit.
    const float focusFactor=o.focalLength/(o.focusDistance-o.focalLength);
    const float imageDistance=z*o.focalLength/(z-o.focalLength);
    const float focusedImage=o.focalLength*(1+focusFactor);
    const float result=std::abs(imageDistance-focusedImage)*
        (o.inverseFilmScale*((128.f*(1.f/o.aperture/2.f))/float(o.renderWidth)));
    require(std::isfinite(result),"Nonfinite depth-of-field optical radius");return result;
}
LayerSampling sampling(float r,bool forceMedium){
    require(std::isfinite(r)&&r>=0&&r<=25,"Unsupported depth-of-field layer radius");
    if(r<1.2f){const float fraction=r/1.2f;return {128,uint8_t(rounded(128*fraction)),.6f+.6f*fraction};}
    if(r<2.8f)return {128,128,r};
    // Exact float bits0x407c0fc1 from1cd440..448.
    if(r<3.9384615421295166f||forceMedium)return {91,128,91*r/128};
    return {64,128,64*r/128};
}
std::vector<GaussianTap> gaussian(float r){
    require(positive(r)&&r<=25,"Unsupported depth-of-field Gaussian radius");
    std::array<float,256> weights{};weights[0]=1;float sum=1;
    size_t last=1;
    for(;last<255;++last){const float i=float(last);weights[last]=std::exp((-1.625f/(r*r))*i*i);
        sum+=2*weights[last];if(weights[last]<1.f/5100.f)break;}
    size_t firstSmall=0;
    for(;firstSmall<=last;++firstSmall){weights[firstSmall]/=sum;if(weights[firstSmall]<1.f/510.f)break;}
    if(firstSmall==last+1)--firstSmall;
    const size_t count=std::min(size_t(128),(firstSmall/2)*2);
    std::vector<GaussianTap> result;result.reserve(count);float compensation=1;
    int previousAlpha=0;
    for(size_t i=0;i<count;i+=2){
        const int first=rounded(128*weights[i+1]),second=rounded(128*weights[i+2]);
        const int total=first+second;if(!total)continue;
        if(!result.empty()){require(previousAlpha<128,"Singular Gaussian blend compensation");compensation*=128.f/(128-previousAlpha);}
        const int positiveAlpha=rounded(compensation*total);
        require(positiveAlpha>=0&&positiveAlpha<128,"Unsupported Gaussian blend opacity");
        compensation*=128.f/(128-positiveAlpha);
        const int negativeAlpha=rounded(compensation*total);
        require(negativeAlpha>=0&&negativeAlpha<128,"Unsupported Gaussian blend opacity");
        const int offset=int((i+1)*16)+16*second/total;
        result.push_back({uint16_t(positiveAlpha),int16_t(offset)});
        result.push_back({uint16_t(negativeAlpha),int16_t(-offset)});
        previousAlpha=negativeAlpha;
    }
    return result;
}
std::array<MaskEntry,256> mask(const MaskInput& in,bool foreground){
    const auto& k=in.knots;
    // Source foreground clamp sentinel is500 (1cc160), beyond the LUT's
    // sampled range. Off-table boundary knots are therefore valid.
    for(size_t i=0;i<k.size();++i){require(std::isfinite(k[i])&&k[i]>=0,"Invalid depth-of-field mask knot");
        if(i)require(foreground?k[i]>=k[i-1]:k[i]<=k[i-1],"Unordered depth-of-field mask knots");}
    require(std::isfinite(in.radiusAtInner[0])&&in.radiusAtInner[0]>=0&&positive(in.radiusAtInner[1]),
        "Invalid depth-of-field mask radii");
    for(float r:in.radii)require(std::isfinite(r)&&r>=0,"Invalid depth-of-field radius table");
    const float inverse=1/in.radiusAtInner[1],firstAmount=128*in.radiusAtInner[0]*inverse;
    require(std::isfinite(inverse)&&std::isfinite(firstAmount)&&firstAmount<=65535,
        "Unsupported depth-of-field mask ratio");
    for(float r:in.radii)require(std::isfinite(128*r*inverse)&&128*r*inverse<=65535,
        "Unsupported depth-of-field radius-table ratio");
    const int foregroundThreshold=rounded(firstAmount); // f13=0 in1c9934 caller.
    std::array<MaskEntry,256> out{};
    for(size_t i=0;i<out.size();++i){const float d=float(i);int a=0;
        if(foreground){
            if(d<k[0]||d>k[4])a=0;
            else if(d<k[1])a=rounded(firstAmount*(1-(d-k[1])/(k[0]-k[1])));
            else if(d<=k[2])a=rounded(128*in.radii[i]*inverse);
            else if(d<=k[3])a=128;
            else a=k[3]==k[4]?128:rounded(128*(d-k[4])/(k[3]-k[4]));
        }else{
            if(d>k[0]||d<k[4])a=0;
            else if(d>k[1])a=rounded(firstAmount*(1-(d-k[1])/(k[0]-k[1])));
            else if(d>k[2])a=rounded(128*in.radii[i]*inverse);
            else if(d>k[3])a=128;
            else a=k[3]==k[4]?128:rounded(128*(d-k[4])/(k[3]-k[4]));
        }
        a=std::clamp(a,0,255);
        out[i]={uint8_t(a),uint8_t((foreground?a>foregroundThreshold:a>=19)?128:0)};
    }
    return out;
}
}
