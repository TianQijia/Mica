#pragma once
// GSC1 mode 4 uses the same restart rectangle, prediction, residual
// permutation and integer probabilities on every device.
namespace gsc_pal_ans {
using B = unsigned char;
using U = unsigned;
using Wide = gsc_math::Wide;
GSC_CONST U mask = 0xffffffffu, side = gsc_layout::fitWidth, rows = gsc_layout::rows;
GSC_CONST U pitch = side * rows + 4, precision = 12, scale = 1u << precision;
GSC_CONST U low = 1u << 15, bins = 256, contexts = 8;
GSC_CONST U model = bins;
GSC_CONST U absent = 0xffffffffu;

GSC_FN U groups(U n, U k) { return (n + k - 1) / k; }
GSC_FN bool valid(U w, U h, U k) {
    return w && w <= 32768 && h && h <= 32768 && w * h <= (1u << 28) && k && k <= 256;
}
GSC_FN U read16(GSC_GLOBAL const B* p) { return U(p[0]) | (U(p[1]) << 8); }
GSC_FN U read32(GSC_GLOBAL const B* p) { return read16(p) | (read16(p+2) << 16); }
GSC_FN void put16(GSC_GLOBAL B* p, U v) { p[0] = B(v); p[1] = B(v >> 8); }
GSC_FN void put32(GSC_GLOBAL B* p, U v) { put16(p,v); put16(p+2,v >> 16); }

struct Region {
    U x, y, w, h;
    GSC_FN Region(U gid, U width, U height) {
        const U nx = groups(width, side);
        x = gid % nx * side;
        y = gid / nx * rows;
        w = min(width - x, side);
        h = min(height - y, rows);
    }
};
GSC_FN U above(U l, U u, U ul) {
    const U d = U(abs(int(l) - int(ul)) + abs(int(u) - int(ul)));
    return min(7u, U(31 - gsc_math::leadingZeros(d + 1)));
}
GSC_FN U predict(U l, U u, U ul) {
    return U(max(int(min(l,u)), min(int(max(l,u)), int(l+u) - int(ul))));
}
// Rank the two-sided interval around prediction first, then the single
// remaining side. This is a permutation of [0,k) for every prediction.
GSC_FN U residual(U index, U p, U k) {
    const U m = min(p, k-1-p), d = U(abs(int(index)-int(p)));
    return d > m ? d+m : 2*d-U(index<p);
}
GSC_FN U restore(U code, U p, U k) {
    const U m = min(p, k-1-p);
    if (code > 2*m) return p == m ? code : k-1-code;
    return (code & 1) ? p - ((code+1) >> 1) : p + (code >> 1);
}
GSC_FN U symbol(GSC_GLOBAL const B* q, U x, U y, U stride, U k) {
    const U l = x ? q[-1] : 0;
    const U u = y ? q[-int(stride)] : 0;
    const U ul = x && y ? q[-1-int(stride)] : 0;
    return above(l,u,ul) * bins + residual(q[0], predict(l,u,ul), k);
}

GSC_FN U quantize(U maximum, U n) {
    if (!n) return 0;
    const U ratio=(maximum+n/2)/n;
    U e=31-gsc_math::leadingZeros(ratio);
    if (e<14 && (ratio<<6) > (90u<<e)) ++e;
    return 15u-min(e,14u);
}
GSC_FN U cumulative(U prefix, U total) {
    // Top 9 bits count the present symbols; 23 bits suffice for up to
    // 256 * 16384 weight. The multiply requires 64 bits before division.
    return (prefix >> 23) + U(Wide(prefix & 0x7fffffu)*(scale-(total >> 23))/(total & 0x7fffffu));
}
} // namespace gsc_pal_ans
