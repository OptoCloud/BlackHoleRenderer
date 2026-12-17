// Conservative null capture predicate: an inbound ray is certain to be captured when the
// radial potential R(r) stays positive from its radius down to the horizon (no turning
// point). Positive stationary points are isolated by monotone intervals of R', avoiding
// trigonometric cubic solvers in fp64 code. "Conservative" = it may say no for a ray
// that is captured, never yes for one that escapes (GpuShaders.CaptureShortcut* tests).
#ifndef BLACKHOLE_CAPTURE_KS_HLSL
#define BLACKHOLE_CAPTURE_KS_HLSL

#include "KerrSchildKS.hlsl"

double CapturePotentialKS(double r, double P, double Q, double C)
{
    return ((r*r+P)*r+Q)*r+C;
}

bool CaptureNodeKS(double r,double P,double Q,double C,double M)
{
    return CapturePotentialKS(r,P,Q,C) > 1e-3*(r*r*r*r+M*M*M*M);
}

double CaptureDerivativeKS(double r,double P,double Q) { return 4.0*r*r*r+2.0*P*r+Q; }

bool CaptureIntervalKS(double lo,double hi,double P,double Q,double C,double M)
{
    double flo=CaptureDerivativeKS(lo,P,Q), fhi=CaptureDerivativeKS(hi,P,Q);
    if ((flo < 0.0) == (fhi < 0.0)) return true; // monotone derivative, no interior extremum
    [loop] for (int i=0;i<40;++i)
    {
        double mid=0.5*(lo+hi);
#ifdef KS_FP32
        // Usually about 24 halvings near the hole. A distant camera can
        // start with a much wider interval, so keep the full limit there.
        if (mid == lo || mid == hi) break;
#endif
        double fm=CaptureDerivativeKS(mid,P,Q);
        if ((fm < 0.0) == (flo < 0.0)) { lo=mid; flo=fm; }
        else hi=mid;
    }
    return CaptureNodeKS(0.5*(lo+hi),P,Q,C,M);
}

bool GuaranteedCaptureKS(double3 pos,double4 p,double M,double a,double rH)
{
#ifdef KS_ON_CAPTURE_CHECK
    KS_ON_CAPTURE_CHECK();
#endif
    KSPoint k=EvalKS(pos,M,a);
    double E=-p[0];
    if (abs(E)<1e-12 || k.r<=rH) return false;
    double lp=SumDot(k.l_up,p);
    double3 v=p.yzw-k.f*k.l_up.yzw*lp;
    double r=k.r, r2=r*r;
    double sigmaRdot=dot(SigmaGradRKS(pos,r,a),v);
    if (sigmaRdot>=0.0) return false;
    double lam=(pos.x*p[2]-pos.y*p[1])/E;
    double delta=r2-2.0*M*r+a*a;
    if (delta<=0.0) return false;
    double R0=r2*r2+(a*a-lam*lam)*r2+2.0*M*(lam-a)*(lam-a)*r;
    double eta=(R0-(sigmaRdot/E)*(sigmaRdot/E))/delta;
    double P=a*a-lam*lam-eta;
    double Q=2.0*M*((lam-a)*(lam-a)+eta), C=-a*a*eta;
    if (!CaptureNodeKS(rH,P,Q,C,M) || !CaptureNodeKS(r,P,Q,C,M)) return false;
    // R''=12r^2+2P has at most one positive zero.
    double split=P<0.0 ? clamp(SqrtKS(-P/6.0),rH,r) : rH;
    return CaptureIntervalKS(rH,split,P,Q,C,M) && CaptureIntervalKS(split,r,P,Q,C,M);
}

#endif
