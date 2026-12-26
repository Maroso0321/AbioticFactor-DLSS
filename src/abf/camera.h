#pragma once
#include "game.h"
#include "nv/streamline.h"
#include <cmath>
namespace abf {
struct Matrix {
    double a[4][4];
    Matrix operator*(const Matrix& o) const{
        Matrix r{};
        for(int i=0;i<4;++i)for(int j=0;j<4;++j)for(int k=0;k<4;++k)
            r.a[i][j]+=a[i][k]*o.a[k][j];
        return r;
    }
    bool invert(Matrix& out) const {
        Matrix m=*this;out={};for(int i=0;i<4;++i)out.a[i][i]=1.;
        for(int j=0;j<4;++j){
            int k=j;
            for(int r=j+1;r<4;++r) if(fabs(m.a[r][j])>fabs(m.a[k][j]))k=r;
            if(k!=j){std::swap(m.a[k],m.a[j]);std::swap(out.a[k],out.a[j]);}
            auto d=m.a[j][j];if(!(fabs(d)>1.e-13))return false;
            for(int i=0;i<4;++i){m.a[j][i]/=d;out.a[j][i]/=d;}
            for(int r=0;r<4;++r)if(r!=j){
                d=m.a[r][j];for(int i=0;i<4;++i){m.a[r][i]-=d*m.a[j][i];out.a[r][i]-=d*out.a[j][i];}
            }
        }
        return true;
    }
    void store(float* dst) const {
        for(int i=0;i<4;++i)for(int j=0;j<4;++j)dst[i*4+j]=float(a[i][j]);
    }
};
struct View {
    nv::Camera camera{};
    Rect input{},output{};
    uint32_t frame=0;
    bool paused=false;
    float exposure=1;
};
inline bool readView(void* v,void* params,View& dst){
    if(!v||!params||field<int>(params,0)>1||field<bool>(v,0x1b08)||field<bool>(v,0x1b0b)||field<bool>(v,0x1b0c))return false;
    auto& c=dst.camera;
    dst.input=field<Rect>(params,0x8);dst.output=field<Rect>(params,0x18);
    if(dst.output.l||dst.output.t||dst.input.l||dst.input.t||dst.input.r<=0||dst.input.b<=0)return false;
    auto cur=static_cast<byte*>(v)+0x370;
    auto prev=static_cast<byte*>(v)+0xb8d0+0x10;
    auto proj=field<Matrix>(cur,0x80);
    auto invView=field<Matrix>(cur,0x200);
    Matrix inv{};
    if(!proj.invert(inv)||!(proj.a[0][0]>0&&proj.a[1][1]>0))return false;
    dst.exposure=field<float>(v,0xc524);
    c.jitterX=float(field<double>(v,0xb8b0));c.jitterY=float(field<double>(v,0xb8b8));
    c.aspect=float(proj.a[1][1]/proj.a[0][0]);
    c.verticalFov=float(2*atan(1./proj.a[1][1]));
    c.nearZ=float(fabs(proj.a[3][2]));
    c.farZ=1.e7f;
    c.reset=field<bool>(v,0x1aec)||!field<Rect>(v,0xb8d0).width();
    c.reversedZ=true;
    proj.store(c.viewToClip);
    auto combined=inv*invView*(c.reset?field<Matrix>(cur,0x180):field<Matrix>(prev,0x180))*
        (c.reset?proj:field<Matrix>(prev,0x80));
    combined.store(c.clipToPrevClip);
    for(int j=0;j<3;++j){
        c.right[j]=float(invView.a[0][j]);c.up[j]=float(invView.a[1][j]);
        c.forward[j]=float(invView.a[2][j]);c.position[j]=float(invView.a[3][j]);
    }
    return std::isfinite(dst.exposure)&&dst.exposure>0&&c.nearZ>0;
}
}
