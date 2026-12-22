#include "gsp/ir.h"
#include <string.h>

/* Decode one UTF-8 codepoint (RFC 3629); malformed sequences step 1 byte -> U+FFFD. */
uint32_t gsp_utf8_next(const char *s, uint32_t len, uint32_t *out_cp)
{
    if (!s || len == 0u) {
        if (out_cp) *out_cp = 0u;
        return 0u;
    }
    uint8_t b0 = (uint8_t)s[0];
    if (b0 < 0x80u) {
        if (out_cp) *out_cp = b0;
        return 1u;
    }
    if ((b0 & 0xE0u) == 0xC0u && len >= 2u) {
        uint8_t b1 = (uint8_t)s[1];
        if ((b1 & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(b1 & 0x3Fu);
            if (cp >= 0x80u) {
                if (out_cp) *out_cp = cp;
                return 2u;
            }
        }
    } else if ((b0 & 0xF0u) == 0xE0u && len >= 3u) {
        uint8_t b1 = (uint8_t)s[1], b2 = (uint8_t)s[2];
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(b0 & 0x0Fu) << 12) |
                          ((uint32_t)(b1 & 0x3Fu) << 6)  |
                           (uint32_t)(b2 & 0x3Fu);
            if (cp >= 0x800u && !(cp >= 0xD800u && cp <= 0xDFFFu)) {
                if (out_cp) *out_cp = cp;
                return 3u;
            }
        }
    } else if ((b0 & 0xF8u) == 0xF0u && len >= 4u) {
        uint8_t b1 = (uint8_t)s[1], b2 = (uint8_t)s[2], b3 = (uint8_t)s[3];
        if ((b1 & 0xC0u) == 0x80u && (b2 & 0xC0u) == 0x80u && (b3 & 0xC0u) == 0x80u) {
            uint32_t cp = ((uint32_t)(b0 & 0x07u) << 18) |
                          ((uint32_t)(b1 & 0x3Fu) << 12) |
                          ((uint32_t)(b2 & 0x3Fu) << 6)  |
                           (uint32_t)(b3 & 0x3Fu);
            if (cp >= 0x10000u && cp <= 0x10FFFFu) {
                if (out_cp) *out_cp = cp;
                return 4u;
            }
        }
    }
    if (out_cp) *out_cp = 0xFFFDu;
    return 1u;
}

void gsp_dl_iter_init(gsp_dl_iter_t *it, const void *dl, uint32_t len)
{
    if (!it) return;
    it->dl  = (const uint8_t *)dl;
    it->len = len;
    it->off = 0u;
}

int32_t gsp_dl_iter_next(gsp_dl_iter_t *it, gsp_cmd_view_t *out)
{
    if (!it || !out) return GSP_ERR_INVAL;
    if (it->len == 0u) return 0;
    if (!it->dl || (it->len & 3u) != 0u) return GSP_ERR_CORRUPT;
    if (it->off >= it->len) return 0;
    if ((it->len - it->off) < sizeof(gsp_cmd_hdr_t)) return GSP_ERR_CORRUPT;

    const uint8_t *cmd = it->dl + it->off;
    gsp_cmd_hdr_t hdr;
    memcpy(&hdr, cmd, sizeof(hdr));
    if (hdr.size < sizeof(gsp_cmd_hdr_t) || (hdr.size & 3u) != 0u ||
        (uint32_t)hdr.size > (it->len - it->off)) {
        return GSP_ERR_CORRUPT;
    }

    out->hdr = hdr;

    switch (hdr.op) {
    case GSP_OP_NOP:
        break;

    case GSP_OP_STATE:
        if (hdr.size < sizeof(gsp_cmd_state_t)) return GSP_ERR_CORRUPT;
        memcpy(&out->u.state, cmd, sizeof(out->u.state));
        break;

    case GSP_OP_RRECT: {
        if (hdr.size < sizeof(gsp_cmd_rrect_t)) return GSP_ERR_CORRUPT;
        memcpy(&out->u.rrect.base, cmd, sizeof(out->u.rrect.base));
        out->u.rrect.fill_col2 = out->u.rrect.base.fill_col;
        if (hdr.flags & (GSP_RRECT_GRAD_V | GSP_RRECT_GRAD_H)) {
            if (hdr.size < sizeof(gsp_cmd_rrect_t) + 4u) return GSP_ERR_CORRUPT;
            memcpy(&out->u.rrect.fill_col2, cmd + sizeof(gsp_cmd_rrect_t), 4u);
        }
        break;
    }

    case GSP_OP_ARC:
        if (hdr.size < sizeof(gsp_cmd_arc_t)) return GSP_ERR_CORRUPT;
        memcpy(&out->u.arc, cmd, sizeof(out->u.arc));
        break;

    case GSP_OP_POLY: {
        if (hdr.size < sizeof(gsp_cmd_poly_t)) return GSP_ERR_CORRUPT;
        memcpy(&out->u.poly.base, cmd, sizeof(out->u.poly.base));
        uint32_t poff = sizeof(gsp_cmd_poly_t);
        out->u.poly.has_halo = (hdr.flags & GSP_POLY_HALO) != 0u;
        if (out->u.poly.has_halo) {
            if (hdr.size < poff + sizeof(gsp_poly_halo_t)) return GSP_ERR_CORRUPT;
            memcpy(&out->u.poly.halo, cmd + poff, sizeof(gsp_poly_halo_t));
            poff += sizeof(gsp_poly_halo_t);
        }
        if (hdr.size < poff + (uint32_t)out->u.poly.base.count * sizeof(gsp_pt_t)) {
            return GSP_ERR_CORRUPT;
        }
        out->u.poly.pts = (const gsp_pt_t *)(cmd + poff);
        break;
    }

    case GSP_OP_TRIS: {
        if (hdr.size < sizeof(gsp_cmd_tris_t)) return GSP_ERR_CORRUPT;
        memcpy(&out->u.tris.base, cmd, sizeof(out->u.tris.base));
        uint32_t elem = (hdr.flags & GSP_TRIS_VERTEX_COL) ? sizeof(gsp_vtx_t) : sizeof(gsp_pt_t);
        if (hdr.size < sizeof(gsp_cmd_tris_t) + (uint32_t)out->u.tris.base.count * elem) {
            return GSP_ERR_CORRUPT;
        }
        out->u.tris.vdata = cmd + sizeof(gsp_cmd_tris_t);
        break;
    }

    case GSP_OP_TEXT: {
        if (hdr.size < sizeof(gsp_cmd_text_t)) return GSP_ERR_CORRUPT;
        memcpy(&out->u.text.base, cmd, sizeof(out->u.text.base));
        uint32_t toff = sizeof(gsp_cmd_text_t);
        out->u.text.has_outline = (hdr.flags & GSP_TEXT_OUTLINE) != 0u;
        out->u.text.outline_col = 0u;
        if (out->u.text.has_outline) {
            if (hdr.size < toff + 4u) return GSP_ERR_CORRUPT;
            memcpy(&out->u.text.outline_col, cmd + toff, 4u);
            toff += 4u;
        }
        if (hdr.size < toff + gsp_align4(out->u.text.base.text_len)) {
            return GSP_ERR_CORRUPT;
        }
        out->u.text.utf8 = (const char *)(cmd + toff);
        break;
    }

    case GSP_OP_BLIT: {
        if (hdr.size < sizeof(gsp_cmd_blit_t)) return GSP_ERR_CORRUPT;
        memcpy(&out->u.blit.base, cmd, sizeof(out->u.blit.base));
        out->u.blit.has_src = (hdr.flags & GSP_BLIT_SRC_RECT) != 0u;
        if (out->u.blit.has_src) {
            if (hdr.size < sizeof(gsp_cmd_blit_t) + sizeof(gsp_src_rect_t)) {
                return GSP_ERR_CORRUPT;
            }
            memcpy(&out->u.blit.src, cmd + sizeof(gsp_cmd_blit_t), sizeof(gsp_src_rect_t));
        }
        break;
    }

    case GSP_OP_CALL:
        if (hdr.size < sizeof(gsp_cmd_call_t)) return GSP_ERR_CORRUPT;
        memcpy(&out->u.call, cmd, sizeof(out->u.call));
        break;

    default:
        /* Forward-compatible skip of unknown opcode using validated aligned hdr.size. */
        break;
    }

    it->off += hdr.size;
    return 1;
}

gsp_err_t gsp_dl_validate(const void *dl, uint32_t len)
{
    if (len == 0u) return GSP_OK;
    gsp_dl_iter_t it;
    gsp_cmd_view_t cmd;
    gsp_dl_iter_init(&it, dl, len);
    int32_t rc;
    while ((rc = gsp_dl_iter_next(&it, &cmd)) > 0) {
    }
    return (rc == 0) ? GSP_OK : (gsp_err_t)rc;
}

void gsp_text_measure_default(const char *utf8, uint32_t len, gsp_fx_t size_q4,
                              gsp_fx_t *out_w_q4, gsp_fx_t *out_h_q4)
{
    int32_t em    = (size_q4 > 0) ? (int32_t)size_q4 : GSP_PX(8);
    int32_t half  = (em * 5 + 4) / 8;  /* ~0.625 em for ASCII / half-width */
    int32_t lineh = (em * 5 + 2) / 4;  /* 1.25 em line spacing */

    int32_t max_w = 0, cur_w = 0, lines = 1;
    uint32_t pos = 0u;
    while (pos < len) {
        uint32_t cp = 0u;
        uint32_t step = gsp_utf8_next(utf8 + pos, len - pos, &cp);
        if (step == 0u) break;
        pos += step;
        if (cp == '\n') {
            if (cur_w > max_w) max_w = cur_w;
            cur_w = 0;
            lines++;
        } else {
            /* Full-width CJK & emoji range uses 1.0 em; ASCII/Latin uses ~0.625 em */
            cur_w += (cp >= 0x1100u) ? em : half;
        }
    }
    if (cur_w > max_w) max_w = cur_w;
    int32_t tot_h = (lines > 1) ? ((lines - 1) * lineh + em) : em;

    if (out_w_q4) *out_w_q4 = (gsp_fx_t)(max_w > 32767 ? 32767 : max_w);
    if (out_h_q4) *out_h_q4 = (gsp_fx_t)(tot_h > 32767 ? 32767 : tot_h);
}
