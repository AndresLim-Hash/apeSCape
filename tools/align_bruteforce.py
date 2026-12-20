# Mejor corrección posible (retardo 0..20 ms, polaridad, giro de fase) para los casos sintéticos de tests/AlignTests.cpp,
# con la misma medida: coherencia en <160 Hz durante 150 ms tras cada golpe. Ver docs/13-auto-align.md.
# Uso: python tools/align_bruteforce.py   (necesita numpy; tarda un par de minutos)
import numpy as np

rate = 48000.0
T = 6.0
n = int(T * rate)
t = np.arange(n) / rate

def kick_sample(tt, decay=0.18):
    f0, f1, tau = 50.0, 160.0, 0.03
    return np.sin(2*np.pi*(f0*tt + (f1-f0)*tau*(1-np.exp(-tt/tau)))) * np.exp(-tt/decay)

kick = np.zeros(n); onsets = []
for b in range(int(T/0.5)):
    s = int(round(b*0.5*rate)); onsets.append(s)
    L = int(0.18*6*rate); m = min(L, n-s)
    kick[s:s+m] += 0.9*kick_sample(np.arange(m)/rate)

def biquad_lp(x, hz, q):
    w = 2*np.pi*hz/rate; alpha = np.sin(w)/(2*q); c = np.cos(w); a0 = 1+alpha
    b0=(1-c)/2/a0; b1=(1-c)/a0; b2=b0; a1=-2*c/a0; a2=(1-alpha)/a0
    y = np.zeros_like(x); x1=x2=y1=y2=0.0
    for i,v in enumerate(x):
        yy=b0*v+b1*x1+b2*x2-a1*y1-a2*y2; x2=x1;x1=v;y2=y1;y1=yy; y[i]=yy
    return y

def lowband(x): return biquad_lp(biquad_lp(x,160,0.5412),160,1.3066)

def analytic(x):
    N = len(x); X = np.fft.fft(x); h = np.zeros(N); h[0]=1
    if N%2==0: h[N//2]=1; h[1:N//2]=2
    else: h[1:(N+1)//2]=2
    return np.fft.ifft(X*h)

def frac_delay(x, d):  # retrasa d muestras (exacto en frecuencia)
    N = len(x); f = np.fft.rfftfreq(N)
    return np.fft.irfft(np.fft.rfft(x)*np.exp(-2j*np.pi*f*d), N)

win = int(0.15*rate)
idx = np.concatenate([np.arange(o, o+win) for o in onsets[2:] if o+win < n])
K = lowband(kick)

def best(bass, name):
    B = lowband(bass)
    Ba = analytic(B)
    kk = np.sum(K[idx]**2)
    res = []
    for dms in np.arange(0, 20.01, 0.05):
        d = dms*1e-3*rate
        Bd = frac_delay(Ba.real, d) + 1j*frac_delay(Ba.imag, d)
        # |analítica|^2 = 2 x energía de la señal real: se divide por 2 para normalizar como la coherencia real.
        c = np.sum(K[idx]*Bd[idx]); e = np.sqrt(kk*np.sum(np.abs(Bd[idx])**2)/2)
        # giro óptimo: max Re(c e^{-iθ}) = |c|; sin giro: Re(c), invertido: -Re(c)
        res.append((dms, c.real/e, abs(c)/e, np.degrees(np.angle(c))))
    res = np.array(res)
    r0 = res[0]
    i_pol = np.argmax(np.abs(res[:,1])); i_rot = np.argmax(res[:,2])
    print(f"{name}: antes {r0[1]:+.3f} | solo polaridad: {abs(r0[1]):.3f} ({'inv' if r0[1]<0 else 'normal'}) | "
          f"solo giro: {r0[2]:.3f} (fase {r0[3]:+.0f}°) | retardo+pol: {abs(res[i_pol,1]):.3f} @ {res[i_pol,0]:.2f} ms "
          f"{'inv' if res[i_pol,1]<0 else 'normal'} | retardo+giro: {res[i_rot,2]:.3f} @ {res[i_rot,0]:.2f} ms")

def shift(x, ms): return frac_delay(x, ms*1e-3*rate)
best(kick, "idéntico")
best(shift(kick,-3.7)*0.8, "idéntico adelantado 3,7 ms")
best(shift(kick,4.0)*0.8, "idéntico 4 ms tarde")
pl = np.zeros(n)
for o in onsets:
    s = o - int(round(0.002*rate)); L = int(0.45*rate)
    ii = np.arange(L); m = (s+ii>=0)&(s+ii<n)
    pl[(s+ii)[m]] += (-0.6*np.sin(2*np.pi*60*ii/rate)*np.exp(-ii/(0.12*rate)) - 0.15*np.sin(2*np.pi*180*ii/rate)*np.exp(-ii/(0.05*rate)))[m]
best(pl, "pluck 60 Hz, 2 ms antes, contrafase")
best(-0.5*np.sin(2*np.pi*50*t), "sostenido 50 Hz contrafase")
best(0.5*np.sin(2*np.pi*97.3*t+0.7), "97,3 Hz sin relación")
rng = np.random.default_rng(5); best(biquad_lp(rng.normal(0,0.2,n),120,0.7071), "ruido grave")
