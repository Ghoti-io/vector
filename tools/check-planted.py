#!/usr/bin/env python3
#
# Plant one defect at a time in a rule of the load (L1 to L11 of
# documentation/design.md) and require the tests to catch it.
#
# The library is compiled once and its test programs and the fuzz replays over
# the committed corpus are linked once, against a shared library of it. For each
# plant, the file it touches is copied, the defect is written into the copy (the
# text it replaces must occur exactly once, so an edit that silently matches
# nothing cannot pass), the copy is compiled with the library's own flags, and
# the shared library is linked again with it in place of the original. Then the
# programs run, those that caught a defect in that file before first, and the
# quickest first among the others, until one fails or dies by a signal: that is
# a plant caught. A plant that does not build is NOT BUILT and one whose programs
# had to be cut off is at the TIME LIMIT; neither is caught, and each fails this
# check as a plant that is missed does.
#
# Before any plant the unplanted library must pass everything, so that a harness
# that fails everything cannot pass this check, and a file that does not compile
# and a library that never ends must get the verdicts above.
#
# Every verdict is printed at once. The last line counts them, out of the plants
# listed; the counts of all shards add up to the list.
#
# Environment, supplied by `make check-planted`:
#   PLANT_CC, PLANT_CFLAGS      compiler and the library's compile flags with includes
#   PLANT_CCFLAGS               flags for the fuzz replay (CFLAGS and includes)
#   PLANT_CXX                   C++ compiler and flags
#   PLANT_SOURCES               the library's sources
#   PLANT_TEST_OBJS             the unit tests' objects
#   PLANT_LDFLAGS               link flags (dependencies, gtest)
#   PLANT_LD_PATH               LD_LIBRARY_PATH for running
#   PLANT_WORK                  a scratch directory
#
# and by who runs it (all optional):
#   JOBS                        how many plants at once (default: the processors)
#   SHARD=I/N                   every N-th plant from the I-th, for N runs side by side
#   PLANT_SECONDS               the time limit of one plant (default 300 and three times
#                               what the programs take unplanted)
#   PLANT_MEMORY                the address space of one program, in MB (default 2048)
#   PLANT_ONLY                  rule prefixes, with commas between: only those plants
#   PLANT_FILES                 comma-separated source paths: only the plants that edit one of them
#   PLANT_BUILD_ONLY            apply and compile each plant, run nothing: to write plants quickly
#   PLANT_ANCHORS_ONLY          only check that each plant's text is in the source exactly once

import concurrent.futures
import os
import re
import shutil
import signal
import subprocess
import sys
import threading
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# The lowering's walk, which most of the lowering's rules live in.
W = "src/codec/svg/lower/lower_walk.c"
# The paints and the strokes.
S = "src/codec/svg/lower/lower_stroke.c"
# The markers.
M = "src/codec/svg/lower/lower_marker.c"
PR = "src/codec/svg/lower/lower_primitive.c"
LP = "src/codec/svg/lower/lower_path.c"
# Gradients.
GR = "src/codec/svg/lower/lower_gradient.c"
# Clips.
CL = "src/codec/svg/lower/lower_clip.c"
BS = "src/codec/svg/lower/lower_basic_shape.c"
# Text.
TX = "src/codec/svg/lower/lower_text.c"
# The shaping and placing of the characters of a chunk, which the paragraph layout does.
TS = "src/codec/svg/lower/lower_text_shape.c"
# Wrapped text: the properties read and the lines read back from the paragraph layout, which breaks them.
FL = "src/codec/svg/lower/lower_text_flow.c"

# (rule, source file, text, replacement, what the defect is)
PLANTS = [
    # The characters beside the runs of SVG text: what text-transform makes is not what a copy has.
    ("RT", "src/codec/svg/lower/lower_text.c", "ch->written ? ch->written : ch->cp", "ch->cp", "the mapped characters are copied"),
    ("RT", "src/codec/svg/lower/lower_text.c", "written[out] = k ? GVEC_LW_NOT_WRITTEN :", "written[out] = 0 ? GVEC_LW_NOT_WRITTEN :", "a mapping of two characters copies its first twice"),
    ("RT", "src/codec/svg/lower/lower_text.c", "owners[k].start = joined ? owners[k - 1].start : (uint32_t) begin;", "owners[k].start = joined && !k ? owners[k - 1].start : (uint32_t) begin;",
     "the second letter of an expansion takes the next character's cluster"),
    ("L1", "src/core/core.c", 'return "input or output failed";', 'return "ok";',
     "two results share a name"),
    ("L2", "src/stream/stream.c", "    if (n < size && s->source_pos == s->size) {\n      s->eof = true;\n    }\n", "",
     "a short read that reaches the end does not set eof"),
    ("L2", "src/stream/stream.c", "return stream->source_pos - stream->look_len;", "return stream->source_pos;",
     "tell counts peeked bytes as consumed"),
    ("L2", "src/stream/stream.c", "  if (stream->kind == GVEC_STREAM_OUTPUT || !stream->seekable) {",
     "  if (stream->kind == GVEC_STREAM_OUTPUT) {", "a stream that cannot seek seeks"),
    ("L3", "src/core/core.c", "    if (*value == 0) {\n      *value = gvec_limit_defaults[f];",
     "    if (*value == 0) {\n      *value = SIZE_MAX;", "zero means unlimited"),
    ("L3", "src/core/core.c", "else if (*value > gvec_limits_ceiling((GVEC_Limit_Field) f)) {",
     "else if (*value >= gvec_limits_ceiling((GVEC_Limit_Field) f)) {", "a limit at its ceiling is refused"),
    ("L3", "src/core/core.c", "    if (resolved._reserved[i] != 0) {", "    if (0) {", "a reserved byte is accepted"),
    ("L4", "src/core/core.c", "if (diagnostics->count >= cap) {", "if (diagnostics->count > cap) {",
     "one entry past the cap is kept"),
    ("L4", "src/core/core.c", "  entry->element = name;", "  entry->element = element;",
     "the element name is borrowed, not copied"),
    ("L4", "src/core/core.c", "  if (diagnostics->count >= cap) {\n    diagnostics->dropped++;",
     "  if (diagnostics->count >= cap) {\n    ;", "entries past the cap are not counted"),
    ("L5", "src/codec/codec.c", "    if (strcmp(gvec_codecs[i]->name, name) == 0) {",
     "    if (strcmp(gvec_codecs[i]->name, name) != 0) {", "lookup by name returns the wrong codec"),
    ("L6", "src/codec/transport.c", "  if (gvec_transport_is_gzip(out.data, out.size)) {", "  if (0) {",
     "gzip inside gzip is read"),
    ("L6", "src/codec/transport.c", "      gvec_diag_add(diagnostics, GVEC_DIAG_WARNING, GVEC_DIAG_GZIP, 0, 0, 0, pos, NULL,\n"
     "          \"bytes after the last gzip member were ignored\");\n", "",
     "trailing bytes are ignored silently"),
    ("L6", "src/codec/transport.c", "  return size >= 3 && data[0] == 0x1f && data[1] == 0x8b && data[2] == 0x08;",
     "  return size >= 2 && data[0] == 0x1f && data[1] == 0x8b;", "a gzip member with another method is taken for gzip"),
    ("L7", "src/codec/svg/svg_codec.c",
     "if (event.namespace_uri && strcmp(event.namespace_uri, GMARK_TREE_NS_SVG) == 0 && event.local_name &&",
     "if ((!event.namespace_uri || strcmp(event.namespace_uri, GMARK_TREE_NS_SVG) == 0) && event.local_name &&",
     "a root in no namespace is taken for SVG"),
    ("L7", "src/codec/svg/svg_codec.c", "    if (event.type == GMARK_XML_EVENT_ELEMENT_START) {", "    if (1) {",
     "the probe decides at the first event, not the first start tag"),
    ("L7", "src/codec/svg/svg_codec.c", "        if (r == GVEC_ERR_OOM || r == GVEC_ERR_LIMIT) {", "        if (r == GVEC_ERR_OOM) {",
     "a limit reached before the root is reported as not SVG"),
    ("L7", "src/codec/codec.c", "        diagnostics->dropped += why_not.dropped;\n", "",
     "a reason the probe could not keep is lost"),
    ("L8", "src/codec/svg/svg_load.c", "      if (++elements > limits->max_elements) {", "      if (++elements >= limits->max_elements) {",
     "a document of exactly max_elements elements is refused"),
    ("L8", "src/codec/svg/svg_load.c", "        resource.kind != GMARK_TREE_DTD_RESOURCE_GENERAL_ENTITY) {", "        1) {",
     "a skipped general entity is reported as an unread DTD"),
    ("L8", "src/codec/svg/svg_load.c", "      if (gvec_diag_add(diagnostics, GVEC_DIAG_WARNING, GVEC_DIAG_ENTITY_SKIPPED,",
     "      if (gvec_diag_add(NULL, GVEC_DIAG_WARNING, GVEC_DIAG_ENTITY_SKIPPED,",
     "a kept external entity is not reported"),
    ("L8", "src/codec/svg/svg_load.c", "  case GMARK_XML_E_LIMIT_DEPTH:\n    *out = GVEC_LIMIT_DEPTH;",
     "  case GMARK_XML_E_LIMIT_DEPTH:\n    *out = GVEC_LIMIT_ATTRIBUTES;", "the depth limit names the wrong field"),
    ("L9", "src/codec/svg/svg_codec.c", "  out->dtd_mode = GMARK_XML_DTD_PROCESS;", "  out->dtd_mode = GMARK_XML_DTD_OFF;",
     "the internal subset is not processed"),
    ("L9", "src/codec/svg/svg_codec.c", "  out->external_access = GMARK_XML_EXTERNAL_ACCESS_DENY;",
     "  out->external_access = GMARK_XML_EXTERNAL_ACCESS_ALLOW;", "external access is allowed"),
    ("L9", "src/codec/svg/svg_codec.c", "  out->dtd_external_policy = GMARK_XML_DTD_EXTERNAL_SKIP;",
     "  out->dtd_external_policy = GMARK_XML_DTD_EXTERNAL_DENY;", "an external entity fails the load"),
    ("L9", "src/codec/svg/svg_codec.c", "  out->max_depth = limits->max_depth;", "",
     "the depth limit is not passed to the parser"),
    ("L10", "src/codec/codec.c", '{"none", "gzip"}', '{"gzip", "none"}', "the dump names the wrong transport"),
    ("L10", "src/codec/codec.c", "  for (int i = 7; i >= 0; i--) {", "  for (int i = 0; i < 8; i++) {",
     "the hash is read big-endian"),
    # The lowering (story 7): the walk, the two emitters, the viewport maths, the trace.
    ("P1", "src/codec/svg/lower/lower_emit_list.c", "      group.opacity = n->opacity;", "      group.opacity = n->opacity * 0.5;",
     "the list emitter decides an opacity the edit emitter does not (the equality gate)"),
    ("P1", "src/codec/svg/lower/lower_emit_edit.c", "      props.fill_rule = n->rule;\n", "",
     "the edit emitter drops the fill rule the list emitter keeps"),
    ("P1", "src/codec/svg/lower/lower_emit_edit.c", "  return trim(edit, group, position);", "  return GVEC_OK;",
     "a node the document no longer has is left in the scene"),
    ("P1", "src/codec/svg/lower/lower_emit_edit.c",
     "  if (info.parent != parent || gshscene_edit_child(edit, parent, position, &at) != GSHSCENE_OK || at != id) {",
     "  if ((at & 0) != 0) {", "a node found by its key is not moved to where the document now has it"),
    ("P1", "src/codec/svg/lower/lower_entry.c",
     "      gshscene_edit_set_foreground(edit, &options->foreground) != GSHSCENE_OK) {",
     "      0) {", "the foreground option is not set on the edit"),
    ("P2", "src/codec/svg/lower/lower_walk.c", "  uint64_t parts[3] = {element_key, chain, (uint64_t) role};",
     "  uint64_t parts[3] = {element_key, chain & 0, (uint64_t) role};", "two uses of one referent have the same node keys"),
    ("P3", "src/codec/svg/lower/lower_viewport.c", "    double s = par->slice ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);",
     "    double s = (sx < sy ? sx : sy);", "slice is meet"),
    ("P3", "src/codec/svg/lower/lower_viewport.c", "    double ax = (double) (index % 3) / 2.0;", "    double ax = (double) (index / 3) / 2.0;",
     "the horizontal alignment is the vertical one"),
    ("P3", "src/codec/svg/lower/lower_viewport.c", "  *out = round_expansion(&e);",
     "  *out = align * extent - scale * (origin + align * size) + 0 * round_expansion(&e);",
     "the translation is evaluated in plain double arithmetic, not exactly"),
    ("P3", "src/codec/svg/lower/lower_viewport.c", "  if (!grow(&e, align * extent)) {", "  if (!grow(&e, align * extent * 0)) {",
     "the alignment offset is left out of the translation"),
    ("P3", W, "(has_box && (!(box.width > 0) || !(box.height > 0)))", "(0)",
     "a viewBox with no width does not disable rendering"),
    ("P4", W, '  bool clips = !(gvec_lw_keyword_is(&overflow, "visible") || (outermost && gvec_lw_keyword_is(&overflow, "auto")));', '  bool clips = !(outermost && gvec_lw_keyword_is(&overflow, "auto"));',
     "a nested svg with visible overflow is clipped"),
    ("P4", W, "the viewport is past the range the waist can carry\");\n    }\n    clip = gvec_lw_new_node(ctx, GVEC_LW_CLIP);\n    if (!clip) {\n      return GVEC_ERR_OOM;\n    }\n    clip->map = c.local;\n",
     "the viewport is past the range the waist can carry\");\n    }\n    clip = gvec_lw_new_node(ctx, GVEC_LW_CLIP);\n    if (!clip) {\n      return GVEC_ERR_OOM;\n    }\n",
     "the viewport clip is not placed in the parent's space"),
    ("P5", W, "  if (!(opacity < 1) && c->composite == 0 && !c->isolate) {\n    return GVEC_OK;", "  if (!(opacity <= 1) && c->composite == 0 && !c->isolate) {\n    return GVEC_OK;",
     "a group is made for every element"),
    ("P5", W, "  c->draw = c->opacity > 0; /* Opacity zero draws nothing, whatever is inside. */", "  c->draw = true;",
     "an element with opacity zero is drawn"),
    ("P5", W, "  else if (!gvec_lw_compose(frame, &own_map, &c->local)) {", "  else if (!gvec_lw_compose(&own_map, frame, &c->local)) {",
     "a transform composes the wrong way round"),
    ("P6", W, "  if (leaf && !c->visible) {", "  if (leaf && 0 && !c->visible) {",
     "visibility: hidden does not remove a shape"),
    ("P6", W, '  if (r != GVEC_OK || !usable || gvec_lw_keyword_is(&v, "none")) {\n    return r;\n  }\n  if (gvec_lw_keyword_is(&v, "contents")) {',
     '  if (r != GVEC_OK || !usable) {\n    return r;\n  }\n  if (gvec_lw_keyword_is(&v, "contents")) {',
     "display: none does not remove an element"),
    ("P6", W, "  const GVEC_Svg_Element * selected = gvec_svg_element_switch_selected(e);",
     "  const GVEC_Svg_Element * selected = gvec_svg_element_first_child(e);", "a switch draws its first child"),
    ("K7", M, "  if (!start && !end) {\n    slots[n++] = SLOT_MID;", "  if (!start) {\n    slots[n++] = SLOT_MID;", "the last vertex is a mid as well as an end"),
    ("K7", M, "  if (end) {\n    slots[n++] = SLOT_END;", "  if (end) {\n    slots[n++] = SLOT_START;", "the end marker is the start's"),
    ("K7", M, "  if (start) {\n    slots[n++] = SLOT_START;", "  if (start) {\n    slots[n++] = SLOT_MID;", "the start marker is the mid's"),
    ("K8", M, "slot == SLOT_START ? -1 : 1;", "slot == SLOT_START ? 1 : 1;", "auto-start-reverse does not turn the start"),
    ("K8", M, "double dx = sign * dir.x, dy = sign * dir.y;", "double dx = sign + 0 * dir.x, dy = 0 * dir.y;", "auto takes no direction from the vertex"),
    ("K8", M, "gshgeom_map_rotate(GSHGEOM_ANGLE_DEGREES, m->orient.angle, &rotation)", "gshgeom_map_rotate(GSHGEOM_ANGLE_RADIANS, m->orient.angle, &rotation)",
     "an angle is in radians"),
    ("K8", M, "w.scale[slot] = index == 0 ? 1 : stroke_width;", "w.scale[slot] = 1 + 0 * stroke_width;", "markerUnits strokeWidth does not scale"),
    ("K8", M, "w.scale[slot] = index == 0 ? 1 : stroke_width;", "w.scale[slot] = stroke_width;", "markerUnits userSpaceOnUse scales"),
    ("K8", M, "  m->fixed = move;", "  (void) move;\n  gshgeom_map_identity(2, &m->fixed);", "the reference point is not put on the vertex"),
    ("K8", M, "      v = origin + extent * v / 100.0;", "      v = 0 * origin + extent * v / 100.0;", "a reference point's percentage is not of the viewBox from its origin"),
    ("K8", M, "((w->step = step), true) &&\n         gvec_lw_compose(w->local, &step, out);", "((w->step = step), true) &&\n         ((*out = step), w->local != NULL);",
     "the shape's own map does not carry its markers"),
    ("K8", M, "  if (!(gvec_lw_keyword_is(&overflow, \"visible\") || gvec_lw_keyword_is(&overflow, \"auto\"))) {", "  if (0) {",
     "a marker never clips"),
    ("K8", M, "  if (!(gvec_lw_keyword_is(&overflow, \"visible\") || gvec_lw_keyword_is(&overflow, \"auto\"))) {", "  if (1) {",
     "a marker with overflow visible clips"),
    ("K8", M, "    r = gvec_lw_rect_path(ctx, 0, 0, w, h, &geometry, &m->clip);", "    r = gvec_lw_rect_path(ctx, 0, 0, h, w, &geometry, &m->clip);",
     "the clip swaps the viewport's sides"),
    ("K9", M, '  ctx->context = w->context;\n', '  ctx->context = w->context;\n  ctx->context.fill = w->context.stroke;\n  ctx->context.stroke = w->context.fill;\n',
     "context-fill and context-stroke are swapped"),
    ("K9", M, '  w.context.set = true;', '  w.context.set = false;', "context paint is not available in a marker"),
    ("K9", M, "  if (w.hits > ctx->caps.marker_instances - (ctx->marker_instances < ctx->caps.marker_instances ? ctx->marker_instances : ctx->caps.marker_instances)) {",
     "  if (w.hits > ctx->caps.marker_instances) {", "the instance limit is not the document's"),
    ("K9", M, "  if (w.hits > ctx->caps.marker_instances - (", "  if (w.hits >= ctx->caps.marker_instances - (", "an element at the instance limit is refused"),
    ("K9", M, "  ctx->marker_instances++;\n", "", "the instances made are not counted"),
    ("K9", M, "    out->refused = true;\n    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, \"the element has more marker instances",
     "    out->refused = false;\n    return gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, \"the element has more marker instances",
     "an element past the limit is drawn without its markers"),
    ("K9", M, "  if (ctx->levels + 3 > ctx->caps.node_depth || ctx->picture_depth + 1 > ctx->caps.picture_depth) {\n    w->refused = true;",
     "  if (ctx->levels + 3 > ctx->caps.node_depth) {\n    w->refused = true;", "marker pictures nest without a bound"),
    ("K9", W, '    ctx->context.set = true;', '    ctx->context.set = false;',
     "a use's referent does not see the use's paint"),
    ("X1", LP, "s->large_arc,\n          s->sweep, NULL);", "s->sweep,\n          s->large_arc, NULL);", "an arc's two flags are exchanged"),
    ("X1", LP, "s->rx, s->ry, s->rotation, GSHGEOM_ANGLE_DEGREES", "s->rx, s->ry, -s->rotation, GSHGEOM_ANGLE_DEGREES",
     "an arc's rotation turns the other way"),
    ("X1", LP, "s->rx, s->ry, s->rotation, GSHGEOM_ANGLE_DEGREES", "s->ry, s->rx, s->rotation, GSHGEOM_ANGLE_DEGREES", "an arc's radii are exchanged"),
    ("X1", LP, "    case GVEC_SVG_SEGMENT_ARC: /* An arc to its own start adds nothing (SVG 2, 9.5.1). */\n",
     "    case GVEC_SVG_SEGMENT_ARC:\n      drawn = true;\n", "an arc to its own start is drawn"),
    ("X2", PR, "  if (rx > w / 2) {", "  if (rx > w) {", "a horizontal corner radius is not clamped to half the width"),
    ("X2", PR, "  if (ry > h / 2) {", "  if (ry > h) {", "a vertical corner radius is not clamped to half the height"),
    ("X2", PR, "    rx = ry; /* Both `auto` leaves both at 0: square. */", "    rx = 0;", "an auto rx does not take ry"),
    ("X2", PR, "  if (!(w > 0) || !(h > 0)) {", "  if (!(w > 0) && !(h > 0)) {", "a rect of no width or no height is drawn"),
    ("X2", PR, "      p.r[i].rx = rx;\n      p.r[i].ry = ry;", "      p.r[i].rx = ry;\n      p.r[i].ry = rx;", "a corner's radii are exchanged"),
    ("X3", PR, "      ry = rx;\n      ry_auto = rx_auto;", "      ry = rx * 2;\n      ry_auto = rx_auto;", "a circle is an ellipse of unequal radii"),
    ("S11", LP, "  if (!gvec_svg_css_string(&ctx->arena, text + 1, n - 2, &text, &n)) {", "  text++;\n  n -= 2;\n  if (0) {", "the escapes of the d property's string are not read"),
    ("H26", TX, "      anchor = 1.0 - anchor;", "      anchor = anchor;", "the start of right-to-left text is its left edge"),
    ("H27", TS, "(sideways ? (run->orientation == GLAYINLINE_ORIENT_RUN_CCW ? -90.0 : 90.0) : 0.0)", "(sideways ? (run->orientation == GLAYINLINE_ORIENT_RUN_CCW ? -90.0 : 0.0) : 0.0)", "a letter of vertical text does not lie on its side"),
    ("H27", TS, "t->styles[0].orientation != 2 ? 1 : 0;", "t->styles[0].orientation != 2 ? 0 : 0;", "vertical text is not set on its central baseline"),
    ("H28", TX, "!(mid >= 0 && mid <= length)", "!(mid >= 0 && mid <= length + 1e9)", "a glyph past the end of the path is drawn"),
    ("H29", TX, "      r = add_node(t, span, buffer, length, preserve);", "      (void) buffer;", "a tref has no characters"),
    ("H31", TS, "    out->size_adjust.metric = GLAYINLINE_SIZE_ADJUST_EX_HEIGHT;", "    out->size_adjust.metric = GLAYINLINE_SIZE_ADJUST_NONE;", "font-size-adjust is ignored"),
    ("H32", TX, "(tl->length - tl->natural) / (double) (tl->total - 1)", "(tl->length - tl->natural) / (double) tl->total", "a length over several chunks is shared out over one gap too many"),
    ("H33", TX, "        if (t.vertical) {\n          const double down[4]", "        if (t.vertical && false) {\n          const double down[4]", "a stretch of vertical text is along the horizontal"),
    ("H34", TX, "- (t.vertical ? 90.0 : 0.0);", "- 0.0;", "vertical text on a path is turned a quarter too far"),
    ("H35", CL, "text_leaf = ck == GVEC_SVG_KIND_TEXT;", "text_leaf = ck == GVEC_SVG_KIND_TEXT && false;", "a group that holds text has no bounding box"),
    ("P7", W, '  *rule = gvec_lw_keyword_is(&n, "evenodd") ? GSHGEOM_FILL_EVEN_ODD : GSHGEOM_FILL_NONZERO;', "  *rule = GSHGEOM_FILL_NONZERO;",
     "evenodd is nonzero"),
    ("P7", S, "    double alpha = paint->color.color.rgba[3] * opacity;", "    double alpha = paint->color.color.rgba[3] * (opacity * 0 + 1);",
     "fill-opacity and stroke-opacity are not applied"),
    ("P7", S, "    if (paint->color.kind == GVEC_SVG_COLOR_FOREGROUND) {", "    if (0) {", "currentColor is not the foreground"),
    ("K1", S, "  if (!(width > 0) || !(opacity > 0)) {", "  if ((width + opacity) < 0) {", "a stroke that cannot be seen is drawn"),
    ("K1", S, "  style.cap = (uint32_t) index;", "  style.cap = (uint32_t) (index + 1) % 3;", "a cap is named to the waist as the next one"),
    ("K1", S, "  style.join = (uint32_t) index;", "  style.join = (uint32_t) (index + 1) % 5;", "a join is named to the waist as the next one"),
    ("K1", S, "    style.dash_offset = o.kind == GVEC_SVG_STYLE_LENGTH ? o.number : 0;", "    style.dash_offset = (o.kind & 0) ? o.number : 0;",
     "the dash offset is dropped"),
    ("K1", S, "    style.dash_count = w.number_count;", "    style.dash_count = w.number_count > 1 ? w.number_count - 1 : w.number_count;",
     "the last dash is dropped"),
    ("K4", S, "      unscale = 1 / scale;", "      unscale = 1;",
     "non-scaling-stroke is a local width"),
    ("K4", S, "      out->host = true;", "      out->host = false;",
     "a stroke that does not scale is made in the element's space where the way out does not keep shapes"),
    ("K7", M, "      dir.x = v->in.y;\n      dir.y = -v->in.x;", "      dir.x = -v->in.y;\n      dir.y = v->in.x;", "a marker where a path turns back on itself points the other way"),
    ("K9", S, "named->color.is_current) {", "named->color.is_current && 0) {", "a context paint of currentcolor is the color of the context element"),
    ("T7", "src/codec/svg/svg_path.c", "          turn(&a[0], &along, bearing);", "          (void) along;", "a horizontal line is not turned by the bearing"),
    ("K4", S, "  if (fx == EFFECT_OTHER) {", "  if (0) {", "a vector-effect the model does not have is drawn"),
    ("K5", S, "    if (!seen[i] && count < 3) {\n      order[count++]", "    if (!seen[2 - i] && count < 3) {\n      order[count++]",
     "the keywords paint-order leaves out do not follow in the default order"),
    ("K5", S, "        order[count++] = (gvec_lw_part) i;\n      }\n    }\n  }\n  for", "        order[count++] = (gvec_lw_part) (2 - i);\n      }\n    }\n  }\n  for",
     "paint-order is read backwards"),
    ("K6", "src/codec/svg/lower/lower_path.c", "    bool closed = gvec_svg_element_kind(element) == GVEC_SVG_KIND_POLYGON || !for_stroke;",
     "    bool closed = true;", "a polyline is stroked closed"),
    ("K6", "src/codec/svg/lower/lower_path.c", "      drawn = true;\n    }\n    switch (s->kind) {", "      drawn = drawn || 0;\n    }\n    switch (s->kind) {",
     "a subpath of no length is dropped from a stroke"),
    ("K6", W, "  if (parts > 1) {\n    bool usable;\n    r = gvec_lw_paint_order", "  if (0) {\n    bool usable;\n    r = gvec_lw_paint_order",
     "paint-order is not applied"),
    ("K6", W, "    else if (order[i] == GVEC_LW_PART_MARKERS) {", "    else if (0) {", "markers are not drawn"),
    ("P4", W, "        x -= at.x;", "        x += at.x;", "a symbol's reference point is placed on the wrong side of its position"),
    ("P4", W, "      if (!ref_attribute || gvec_svg_attribute_class(ref_attribute) != GVEC_SVG_ATTR_TYPED || !gvec_svg_attribute_length(ref_attribute, &length)) {\n        continue;",
     "      if (!ref_attribute || gvec_svg_attribute_class(ref_attribute) != GVEC_SVG_ATTR_TYPED || !gvec_svg_attribute_length(ref_attribute, &length)) {\n        length.value = 0;\n        length.unit = GVEC_SVG_UNIT_NONE;",
     "a symbol reference point that is not given is taken as zero"),
    ("H1", GR, "  if (cache->bounding_box) {\n    GSHGEOM_Bounds box;", "  if (!cache->bounding_box) {\n    GSHGEOM_Bounds box;",
     "a gradient in user-space units is placed in the bounding box"),
    ("H1", GR, "!gvec_lw_compose(&placed, &cache->transform, &map)", "!gvec_lw_compose(&cache->transform, &placed, &map)",
     "the gradient transform is applied after the bounding box"),
    ("H1", GR, "!(box.max.y > box.min.y)) {", "!(box.max.y > box.min.y - 1)) {", "a bounding box of no height is a place for a gradient"),
    ("H2", GR, "c->singular = !(det != 0) || det - det != 0;", "c->singular = det - det != 0;", "a gradient transform with no inverse is drawn"),
    ("H3", GR, "c->extend = index == 1 ? GSHSCENE_EXTEND_REFLECT : index == 2 ? GSHSCENE_EXTEND_REPEAT : GSHSCENE_EXTEND_PAD;",
     "c->extend = index == 1 ? GSHSCENE_EXTEND_REPEAT : index == 2 ? GSHSCENE_EXTEND_REFLECT : GSHSCENE_EXTEND_PAD;", "reflect and repeat are exchanged"),
    ("H4", GR, "    offset = clamp01(offset);\n", "    offset = offset + 0;\n", "a stop offset is not clamped"),
    ("H4", GR, "    if (offset < previous) {", "    if (0) {", "a stop offset may go backwards"),
    ("H4", GR, "  if (cache->stop_count == 1) {", "  if (cache->stop_count == 99) {", "a gradient of one stop is drawn as a gradient"),
    ("H4", GR, "out->rgba[3] *= opacity;\n  *decision", "out->rgba[3] *= opacity > 0 ? 1 : 0;\n  *decision", "the opacity of the fill is not applied to a solid stop"),
    ("H5", GR, "for (int hops = 0; e && hops < CHAIN_LIMIT && is_gradient(e); hops++, e = gvec_svg_element_href_target_uncut(e)) {\n    if (same_kind",
     "for (int hops = 0; e && hops < CHAIN_LIMIT && is_gradient(e); hops++, e = NULL) {\n    if (same_kind", "an attribute is read from the gradient itself only"),
    ("H5", GR, "gvec_svg_element_href_target_uncut(e)) {\n    for (const GVEC_Svg_Element * c", "NULL) {\n    for (const GVEC_Svg_Element * c",
     "the stops of a referenced gradient are not inherited"),
    ("H6", GR, "  if (cache->linear_rgb) {", "  if (0) {", "linearRGB interpolation is drawn in sRGB"),
    ("H7", GR, "    g.r0 = fr;", "    g.r0 = 0;", "the start circle has no radius"),
    ("H7", GR, "      fx = cx;", "      fx = 0;", "the focal point does not default to the center"),
    ("H7", GR, "    if (rr == 0) {", "    if (rr == -99) {", "a radius of zero is a radial gradient"),
    ("H7", GR, "    if (rr == fr && cx == fx && cy == fy) {", "    if (0) {", "a gradient whose circles are one is what the waist makes of it"),
    ("H8", GR, "  out->rgba[3] = opacity;\n  *decision = opacity > 0", "  out->rgba[3] = opacity > 0 ? 1 : 0;\n  *decision = opacity > 0",
     "the opacity of the fill is not applied to a gradient"),
    ("H8", "src/codec/svg/style/svg_color.c", 'strncasecmp(value->text.data, "currentcolor", value->text.length) == 0) {',
     'strncasecmp(value->text.data, "currentcolor", value->text.length) != 0) {', "a property valued currentColor is not its color"),
    ("H5", "src/codec/svg/svg_api.c", "return e->href_target ? e->href_target : e->cut_target;", "return e->href_target;",
     "the chain of a paint server stops at a reference cycle's cut"),
    ("H9", CL, '"evenodd") ? GSHGEOM_FILL_EVEN_ODD', '"evenoddx") ? GSHGEOM_FILL_EVEN_ODD', "a clip-rule of evenodd is nonzero"),
    ("H9", CL, "return gvec_svg_attribute_keyword(attribute, &which, &name) && which == 1;", "return gvec_svg_attribute_keyword(attribute, &which, &name) && which == 0;",
     "clipPathUnits are exchanged"),
    ("H9", CL, "gvec_lw_compose(map, &placed, out);", "gvec_lw_compose(&placed, map, out);", "the bounding box is applied after the clip's own transform"),
    ("H9", CL, "!(box->max.y > box->min.y)) {\n      *all = true; /* A box of no area", "!(box->max.y > box->min.y - 1)) {\n      *all = true; /* A box of no area",
     "a box of no height is a place for a clip"),
    ("H11", CL, "    if (box->empty || !(box->max.x > box->min.x) || !(box->max.y > box->min.y)) {", "    if (box->empty || !(box->max.x > box->min.x) || !(box->max.y > box->min.y - 1)) {",
     "a group box of no height is a place for a clip"),
    ("H9", CL, "  if (shapes > 1 || list[0].preset || list[0].use_inst) {", "  if (shapes > 99 || list[0].preset || list[0].use_inst) {", "a clipPath of several shapes is clipped to the last"),
    ("H9", CL, "bool shown = !gvec_lw_keyword_is(&v, \"none\") && (", "bool shown = (",
     "a shape of display none is part of the clip"),
    ("H9", CL, "    *state = GVEC_LW_CLIP_ALL; /* A clip of nothing lets nothing through. */", "    *state = GVEC_LW_CLIP_NONE;",
     "a clip of nothing lets everything through"),
    ("H9", CL, "if (kind == 0 || gvec_svg_element_kind(clip_path) != GVEC_SVG_KIND_CLIP_PATH) {", "if (kind == 0) {", "a reference to what is no clipPath is a clip"),
    ("H10", CL, "gvec_svg_element_kind(nested_target) == GVEC_SVG_KIND_CLIP_PATH && !seen_before(c, nested_target)) {",
     "gvec_svg_element_kind(nested_target) == GVEC_SVG_KIND_CLIP_PATH && 0) {", "a clipPath's own clip-path is ignored"),
    ("H10", CL, "gvec_svg_element_kind(own_target) == GVEC_SVG_KIND_CLIP_PATH && !seen_before(c, own_target)) {",
     "gvec_svg_element_kind(own_target) == GVEC_SVG_KIND_CLIP_PATH && 0) {", "a clip shape's own clip-path is ignored"),
    ("H10", CL, "    if (c->seen[i] == clip_path) {\n      return true;", "    if (c->seen[i] == clip_path) {\n      return false;", "a clip chain that comes back is followed again"),
    ("H10", W, "    r = gvec_lw_attach(ctx, clips[i - 1], clips[i]);", "    r = GVEC_OK;", "the nested clips are not attached to each other"),
    ("H11", CL, "      t.count = a->terms[i].count + b->terms[j].count;", "      t.count = a->terms[i].count;", "a clip of a clip shape loses the second of its parts"),
    ("H11", CL, "      members[count].inner_count = t->count - 1;", "      members[count].inner_count = 0;", "a clip shape of several that has a clip-path is lowered as if it had none"),
    ("H11", CL, "    const GVEC_Svg_Instance * inst = which == 0 ? own_inst : ch->use_inst;", "    const GVEC_Svg_Instance * inst = which == 0 ? own_inst : NULL;", "a use child's own clip-path is ignored"),
    ("H6", GR, "g.space.transfer = GCOL_TRANSFER_LINEAR;", "g.space.transfer = GCOL_TRANSFER_SRGB;", "linearRGB interpolates in sRGB"),
    ("H6", GR, "  if (cache->linear_rgb) {\n    /* The stops", "  if (0 && cache->linear_rgb) {\n    /* The stops", "linearRGB is ignored"),
    ("H4", GR, "if (count > limit) {", "if (count > limit + 1) {", "one stop past the limit is drawn"),
    ("H11", BS, "if (top > w) {", "if (top > w * 2) {", "corners that overlap are not scaled"),
    ("H11", BS, "(b->w * b->w + b->h * b->h) / 2.0", "(b->w * b->w + b->h * b->h) / 1.0", "a percentage radius is of the wrong diagonal"),
    ("H11", BS, "  out->rule = GSHGEOM_FILL_NONZERO;\n  fill_rule_word(c, &out->rule);\n  size_t capacity", "  out->rule = GSHGEOM_FILL_NONZERO;\n  size_t capacity", "a polygon's fill rule is ignored"),
    ("H11", BS, "out->ox = b->x;", "out->ox = 0;", "a path() is not placed at the box origin"),
    ("H11", BS, "if (!(radius > 0)) {", "if (radius < 0) {", "a circle of no radius has an area"),
    ("H11", BS, "sum = op == '+' ? sum + term : sum - term;", "sum = op == '+' ? sum - term : sum + term;", "calc() adds what it should subtract"),
    ("H11", BS, "      return BOX_REFUSED; /* it holds what is not measured (a foreignObject) */", "      return BOX_NONE; /* it holds what is not measured (a foreignObject) */", "a group that holds what is not measured is given a box"),
    ("H11", CL, "    if (!drawn) {\n      continue;", "    if (!drawn && 0) {\n      continue;", "a hidden shape adds to the union"),
    ("H11", CL, "    if (geometry != GVEC_LW_GEOMETRY_PATH) {\n      return GVEC_OK;", "    if (geometry != GVEC_LW_GEOMETRY_PATH && 0) {\n      return GVEC_OK;",
     "a shape with no area is a member"),
    ("H11", CL, "      members[count].rule = t->clips[0].rule;", "      members[count].rule = GSHGEOM_FILL_NONZERO;", "a member takes no clip-rule of its own"),
    ("H11", CL, "      members[count].map = t->clips[0].map;", "      memset(&members[count].map, 0, sizeof members[count].map);", "a member takes no transform of its own"),
    ("H11", CL, "  if (count == 0) {\n    *state = GVEC_LW_CLIP_ALL;", "  if (count == 99) {\n    *state = GVEC_LW_CLIP_ALL;", "a union of nothing lets something through"),
    ("H11", CL, "      if (tk != GVEC_SVG_KIND_TEXT && !is_shape(tk)) {\n        continue;", "      if (tk != GVEC_SVG_KIND_TEXT && !is_shape(tk)) {\n        *refused = true;\n        return gvec_lw_refuse(ctx, e, GVEC_LOWER_CLIP_PATH, \"planted\");",
     "a use of a group refuses the clip instead of adding nothing"),
    ("H11", CL, "gshgeom_map_translate(2, x, y, 0, &shift) != GSHGEOM_OK || !gvec_lw_compose(&t, &shift, &placed)",
     "gshgeom_map_translate(2, x * 0, y, 0, &shift) != GSHGEOM_OK || !gvec_lw_compose(&t, &shift, &placed)", "a use in a clip ignores its x"),
    ("H11", CL, "if (gvec_lw_keyword_is(&v, \"none\") || gvec_svg_element_conditional_false(child)) {\n      continue;",
     "if (0 || gvec_svg_element_conditional_false(child)) {\n      continue;", "a shape with display none is in the box of a group"),
    ("H11", CL, "  if (map->m[0][1] == 0 && map->m[1][0] == 0) {\n    GSHGEOM_Point lo, hi;", "  if (1) {\n    GSHGEOM_Point lo, hi;", "a rotated shape is boxed by moving its box"),
    ("H12", GR, "      return gvec_lw_paint_fallback(ctx, inst, paint, opacity, \"an element with no width", "      GVEC_Svg_Paint alone = *paint;\n      alone.has_fallback = false;\n      return gvec_lw_paint_fallback(ctx, inst, &alone, opacity, \"an element with no width", "a gradient on a box of no area ignores its fallback paint"),
    ("H14", W, '    ctx->item_crisp = gvec_lw_keyword_is(&sr, "crispedges") || gvec_lw_keyword_is(&sr, "optimizespeed");', '    ctx->item_crisp = gvec_lw_keyword_is(&sr, "crispedges");', "optimizeSpeed asks for no antialiasing"),
    ("H14", W, '    ctx->item_crisp = gvec_lw_keyword_is(&sr, "crispedges") || gvec_lw_keyword_is(&sr, "optimizespeed");', '    ctx->item_crisp = gvec_lw_keyword_is(&sr, "optimizespeed");', "crispEdges asks for no antialiasing"),
    ("H14", W, "  node->crisp = ctx->item_crisp;", "  node->crisp = false;", "a shape with crispEdges is antialiased"),
    ("H14", "src/codec/svg/lower/lower_emit_list.c", "n->style, &n->map, &n->paint, n->crisp ? GSHSCENE_ANTIALIAS_NONE", "n->style, &n->map, &n->paint, false ? GSHSCENE_ANTIALIAS_NONE", "a crisp stroke is recorded antialiased"),
    ("H14", "src/codec/svg/lower/lower_emit_list.c", "n->rule, &n->paint, n->crisp ? GSHSCENE_ANTIALIAS_NONE", "n->rule, &n->paint, false ? GSHSCENE_ANTIALIAS_NONE", "a crisp fill is recorded antialiased"),
    ("H15", GR, "    if (paint->has_fallback && ctx->options && (ctx->options->flags & GVEC_LOWER_GRADIENT_NO_STOPS_USES_FALLBACK)) {", "    if (0 && paint->has_fallback && ctx->options && (ctx->options->flags & GVEC_LOWER_GRADIENT_NO_STOPS_USES_FALLBACK)) {", "a gradient with no stops ignores the flag and its fallback"),
    ("H15", GR, "    if (paint->has_fallback && ctx->options && (ctx->options->flags & GVEC_LOWER_GRADIENT_NO_STOPS_USES_FALLBACK)) {", "    if (paint->has_fallback && ctx->options && !(ctx->options->flags & GVEC_LOWER_GRADIENT_NO_STOPS_USES_FALLBACK)) {", "a gradient with no stops takes its fallback without being asked"),
    ("H16", W, "    if (t && n > 1 && t[0] == '-' && ((t[1] >= '0' && t[1] <= '9') || t[1] == '.')) {", "    if (0 && t && n > 1 && t[0] == '-' && ((t[1] >= '0' && t[1] <= '9') || t[1] == '.')) {", "a negative size of the root draws the document"),
    ("H13", W, "        *height = no_h ? box.max.y : *height;", "        *height = no_h ? box.max.x : *height;", "a document with no height takes its width from the drawing"),
    ("H13", W, "        *width = no_w ? box.max.x : *width;", "        *width = *width;", "a document with no width is not as wide as its drawing"),
    ("H12", CL, "    if (g == GSHGEOM_ERR_UNSUPPORTED) {", "    if (g == GSHGEOM_ERR_UNSUPPORTED && 0) {", "a path with an arc is not bounded under a map that turns it"),
    ("H12", M, "      if (slot == SLOT_START && (v->flags & GSHGEOM_VERTEX_HAS_OUT)) {", "      if (slot == SLOT_END && (v->flags & GSHGEOM_VERTEX_HAS_OUT)) {", "the start of a closed path is not oriented along its first segment when asked"),
    ("H12", M, "      else if (slot == SLOT_END && (v->flags & GSHGEOM_VERTEX_HAS_IN)) {", "      else if (0 && slot == SLOT_END && (v->flags & GSHGEOM_VERTEX_HAS_IN)) {", "the end of a closed path is not oriented along its closing segment when asked"),
    ("H12", M, "(w->ctx->options->flags & GVEC_LOWER_MARKER_CLOSED_ENDS_OPEN) && (v->flags", "(w->ctx->options->flags & GVEC_LOWER_MARKER_CLOSED_ENDS_OPEN) == 0 && (v->flags", "the ends of a closed path are oriented as an open path's by default instead of when asked"),
    ("H12", M, '    if (pieces[i]->carried) {', '    pieces[i]->inst = NULL;\n    if (pieces[i]->carried) {', "a gradient context paint in a marker is refused"),
    ("H12", M, '!gvec_lw_invert(&w->step, &pieces[i]->back)', '!(pieces[i]->back = w->step, true)', "the marker's placement is not undone for a context gradient"),
    ("H12", S, 'gvec_lw_compose(&own_back, &piece->back, &into)', 'gvec_lw_compose(&piece->back, &own_back, &into)', "a context gradient undoes the shape's map and the marker's in the wrong order"),
    ("H12", W, '          box.min.x += x;', '          box.min.x -= x;', "the box of a use is not moved by its x"),
    ("H12", GR, "      box = *given;", "      box = *given;\n      box.empty = 1;", "a given box is taken as empty"),
    ("H12", W, "  double det = a * d - b * c;", "  double det = a * d + b * c;", "an inverse has the wrong determinant"),
    ("K10", W, "  bool marked = true; /* Every shape has markers (SVG 2, 13.7). */",
     "  bool marked = kind != GVEC_SVG_KIND_RECT;", "a rect has no markers"),
    ("X1", LP, "s->large_arc,\n          s->sweep, NULL);", "s->sweep,\n          s->large_arc, NULL);", "an arc's two flags are exchanged"),
    ("X1", LP, "s->rx, s->ry, s->rotation, GSHGEOM_ANGLE_DEGREES", "s->rx, s->ry, -s->rotation, GSHGEOM_ANGLE_DEGREES",
     "an arc's rotation turns the other way"),
    ("X1", LP, "s->rx, s->ry, s->rotation, GSHGEOM_ANGLE_DEGREES", "s->ry, s->rx, s->rotation, GSHGEOM_ANGLE_DEGREES", "an arc's radii are exchanged"),
    ("X1", LP, "    case GVEC_SVG_SEGMENT_ARC: /* An arc to its own start adds nothing (SVG 2, 9.5.1). */\n",
     "    case GVEC_SVG_SEGMENT_ARC:\n      drawn = true;\n", "an arc to its own start is drawn"),
    ("X2", PR, "  if (rx > w / 2) {", "  if (rx > w) {", "a horizontal corner radius is not clamped to half the width"),
    ("X2", PR, "  if (ry > h / 2) {", "  if (ry > h) {", "a vertical corner radius is not clamped to half the height"),
    ("X2", PR, "    rx = ry; /* Both `auto` leaves both at 0: square. */", "    rx = 0;", "an auto rx does not take ry"),
    ("X2", PR, "  if (!(w > 0) || !(h > 0)) {", "  if (!(w > 0) && !(h > 0)) {", "a rect of no width or no height is drawn"),
    ("X2", PR, "      p.r[i].rx = rx;\n      p.r[i].ry = ry;", "      p.r[i].rx = ry;\n      p.r[i].ry = rx;", "a corner's radii are exchanged"),
    ("X3", PR, "      ry = rx;\n      ry_auto = rx_auto;", "      ry = rx * 2;\n      ry_auto = rx_auto;", "a circle is an ellipse of unequal radii"),
    ("P7", W, '  *rule = gvec_lw_keyword_is(&n, "evenodd") ? GSHGEOM_FILL_EVEN_ODD : GSHGEOM_FILL_NONZERO;', "  *rule = GSHGEOM_FILL_NONZERO;",
     "evenodd is nonzero"),
    ("P7", S, "    double alpha = paint->color.color.rgba[3] * opacity;", "    double alpha = paint->color.color.rgba[3] * (opacity * 0 + 1);",
     "fill-opacity and stroke-opacity are not applied"),
    ("P7", S, "    if (paint->color.kind == GVEC_SVG_COLOR_FOREGROUND) {", "    if (0) {", "currentColor is not the foreground"),
    ("K1", S, "  if (!(width > 0) || !(opacity > 0)) {", "  if ((width + opacity) < 0) {", "a stroke that cannot be seen is drawn"),
    ("K1", S, "  style.cap = (uint32_t) index;", "  style.cap = (uint32_t) (index + 1) % 3;", "a cap is named to the waist as the next one"),
    ("K1", S, "  style.join = (uint32_t) index;", "  style.join = (uint32_t) (index + 1) % 5;", "a join is named to the waist as the next one"),
    ("K1", S, "    style.dash_offset = o.kind == GVEC_SVG_STYLE_LENGTH ? o.number : 0;", "    style.dash_offset = (o.kind & 0) ? o.number : 0;",
     "the dash offset is dropped"),
    ("K1", S, "    style.dash_count = w.number_count;", "    style.dash_count = w.number_count > 1 ? w.number_count - 1 : w.number_count;",
     "the last dash is dropped"),
    ("K4", S, "  if (fx == EFFECT_OTHER) {", "  if (0) {", "a vector-effect the model does not have is drawn"),
    ("K5", S, "    if (!seen[i] && count < 3) {\n      order[count++]", "    if (!seen[2 - i] && count < 3) {\n      order[count++]",
     "the keywords paint-order leaves out do not follow in the default order"),
    ("K5", S, "        order[count++] = (gvec_lw_part) i;\n      }\n    }\n  }\n  for", "        order[count++] = (gvec_lw_part) (2 - i);\n      }\n    }\n  }\n  for",
     "paint-order is read backwards"),
    ("K6", "src/codec/svg/lower/lower_path.c", "    bool closed = gvec_svg_element_kind(element) == GVEC_SVG_KIND_POLYGON || !for_stroke;",
     "    bool closed = true;", "a polyline is stroked closed"),
    ("K6", "src/codec/svg/lower/lower_path.c", "      drawn = true;\n    }\n    switch (s->kind) {", "      drawn = drawn || 0;\n    }\n    switch (s->kind) {",
     "a subpath of no length is dropped from a stroke"),
    ("P7", "src/codec/svg/lower/lower_path.c", "      drawn = drawn || s->x != s->x0 || s->y != s->y0;\n      break;\n    case GVEC_SVG_SEGMENT_QUAD:",
     "      drawn = true;\n      break;\n    case GVEC_SVG_SEGMENT_QUAD:", "a zero-length line is filled"),
    ("P7", W, "GVEC_SVG_PROP_FILL, GVEC_LOWER_UNSUPPORTED_COLOR_SPACE, &v, &usable);",
     "GVEC_SVG_PROP_FILL, GVEC_LOWER_STYLE, &v, &usable);", "a colour the waist cannot carry is refused for another reason"),
    ("P8", W, "  if (gshgeom_map_translate(2, x, y, 0, &shift) != GSHGEOM_OK || !gvec_lw_compose(&c.local, &shift, &placement)) {",
     "  if (gshgeom_map_translate(2, 0, 0, 0, &shift) != GSHGEOM_OK || !gvec_lw_compose(&c.local, &shift, &placement)) {",
     "a use is not moved by its x and y"),
    ("P8", W, "  if (ctx->refused[element->order] & bit) {\n    return GVEC_OK;\n  }", "",
     "an element drawn twice is refused twice"),
    ("P8", W, "  ctx->levels += 2;\n  ctx->picture_depth++;", "  ctx->levels += 1;\n  ctx->picture_depth++;",
     "an instance and its target count as one level"),
    ("P8", "src/codec/svg/lower/lower_emit_list.c", "  return gvec_lw_table_add(ctx, table, use->site, ctx->tracing ? (uint32_t) (picture_table + 1) : 0);",
     "  return gvec_lw_table_add(ctx, table, use->site, 0);", "the trace does not follow an instance into its picture"),
    ("P9", "src/codec/svg/lower/lower_trace.c", "info.has_key && info.key.domain == GVEC_LOWER_KEY_DOMAIN", "info.has_key && 0",
     "an entry of an edit's report is never placed"),
    ("P9", "src/codec/svg/lower/lower_trace.c", "      if (table >= trace->table_count || entry.chain[i] >= trace->tables[table].count) {",
     "      if (table >= trace->table_count) {", "an item the trace does not hold is read past its table"),
    ("P10", W, "  bool fits = saturating_add(parent->weight, weight) <= ctx->caps.expansion &&", "  bool fits = 1; __attribute__((unused)) bool plant_unused = saturating_add(parent->weight, weight) <= ctx->caps.expansion &&",
     "the drawing is not held to the scene's limits"),
    ("P10", W, "  if (ctx->levels + 3 > ctx->caps.node_depth || ctx->picture_depth + 1 > ctx->caps.picture_depth) {",
     "  if (ctx->levels + 3 > ctx->caps.node_depth) {", "pictures nest without a bound"),

    # The typed document (story 5): grammars, build, graph, conditional processing, keys, dump.
    ("T-number", "src/codec/svg/svg_number.c", "  if (flags & GMATH_DECIMAL_OVERFLOW) {", "  if (0) {",
     "a number past the largest double is accepted"),
    ("T-number", "src/codec/svg/svg_number.c", "    if (j == len) {\n      *unit = k_units[i].unit;", "    if (j == len && 0) {\n      *unit = k_units[i].unit;",
     "no unit is recognised"),
    ("T-number", "src/codec/svg/svg_number.c", "    while (j < len && lower((unsigned char) s[start + j]) == (unsigned char) k_units[i].name[j]) {",
     "    while (j < len && (unsigned char) s[start + j] == (unsigned char) k_units[i].name[j]) {",
     "units are case-sensitive"),
    ("T-list", "src/codec/svg/svg_number.c", "    if (comma) {\n      fail(err, comma_at, \"a list may not end in a comma\");",
     "    if (0 && comma) {\n      fail(err, comma_at, \"a list may not end in a comma\");", "a list may end in a comma"),
    ("T-list", "src/codec/svg/svg_number.c", "  size_t keep = count - (count % multiple);", "  size_t keep = count;",
     "an odd point list keeps its dangling coordinate"),
    ("T-list", "src/codec/svg/svg_number.c", "    if (adjacent_negative && s[p] == '-') {", "    if (!adjacent_negative && s[p] == '-') {",
     "a negative coordinate directly after a number is refused in points"),
    ("T-path", "src/codec/svg/svg_path.c", "seg.x1 = last_kind == 'C' ? 2 * cx - lcx : cx;", "seg.x1 = 2 * cx - lcx;",
     "a smooth cubic reflects a control point that is not a cubic's"),
    ("T-path", "src/codec/svg/svg_path.c", "seg.x1 = last_kind == 'Q' ? 2 * cx - lcx : cx;", "seg.x1 = last_kind != 0 ? 2 * cx - lcx : cx;",
     "a smooth quadratic reflects a cubic's control point"),
    ("T-path", "src/codec/svg/svg_path.c", "        seg.x = a[5] + ox;", "        seg.x = a[5];", "an arc's relative end point is not made absolute"),
    ("T-path", "src/codec/svg/svg_path.c", "        seg.kind = GVEC_SVG_SEGMENT_CLOSE;\n        seg.x = sx;",
     "        seg.kind = GVEC_SVG_SEGMENT_CLOSE;\n        seg.x = cx + (sx - sx);", "closepath goes back to the current point"),
    ("T-path", "src/codec/svg/svg_path.c", "    if (first && upper != 'M') {", "    if (0) {", "path data may begin with a lineto"),
    ("T-path", "src/codec/svg/svg_path.c", "if (pos < n && (s[pos] == '0' || s[pos] == '1')) {",
     "if (pos < n && s[pos] >= '0' && s[pos] <= '9') {", "an arc flag may be any digit"),
    ("T-path", "src/codec/svg/svg_path.c", "      if (b.segment_count >= ctx->max_path_segments) {", "      if (b.segment_count > ctx->max_path_segments) {",
     "one segment past the bound is kept"),
    ("T-path", "src/codec/svg/svg_path.c", "        current_letter = relative ? 'l' : 'L';", "        current_letter = 'L';",
     "an implicit repeat after a relative moveto is an absolute lineto"),
    ("T-misc", "src/codec/svg/svg_misc.c", "  if (v[2] < 0 || v[3] < 0) {", "  if (0) {", "a viewBox may have a negative size"),
    ("T-misc", "src/codec/svg/svg_misc.c", "      value.slice = 0;\n      stage = 3;", "      value.slice = 0;\n      stage = 2;",
     "preserveAspectRatio takes meet and slice both"),
    ("T-misc", "src/codec/svg/svg_misc.c", "if (v[i] == '%' && i + 2 < len &&", "if (v[i] == '%' && 0 &&",
     "a fragment is not percent-decoded"),
    ("T-misc", "src/codec/svg/svg_misc.c", "      base64 = 1;\n      head -= 7;", "      base64 = 1;",
     "the base64 marker stays in the parameters"),
    ("T-doc", "src/codec/svg/svg_build.c", "    if (!is_text_reader(e->kind) && all_wsp(data, length)) {", "    if (0) {",
     "white space between the elements of a group is kept"),
    ("T-doc", "src/codec/svg/svg_build.c", "    if (first_time(ctx, \"a:\", a->name)) {", "    if (1) {", "an unknown attribute is noted every time"),
    ("T-doc", "src/codec/svg/svg_build.c", "  if (presentation && strcmp(a->name, \"d\") != 0) {", "  if (0) {",
     "a presentation attribute is parsed as a typed attribute"),
    ("T-doc", "src/codec/svg/svg_build.c", "  if (strcmp(a->name, \"style\") == 0) {", "  if (0) {", "style is a typed string"),
    ("T-doc", "src/codec/svg/svg_build.c", "    if ((view.ns && strcmp(view.ns, GVEC_XMLNS_NS) == 0) || (!view.ns && strcmp(view.local, \"xmlns\") == 0)) {",
     "    if (0) {", "a namespace declaration is kept as an attribute"),
    ("T-doc", "src/codec/svg/svg_build.c", "total > ctx->limits->max_text_bytes", "total >= ctx->limits->max_text_bytes",
     "character data exactly at the bound is refused"),
    ("T-doc", "src/codec/svg/svg_build.c", "  return a->element->order < b->element->order ? -1 : a->element->order > b->element->order ? 1 : 0;",
     "  return a->element->order < b->element->order ? 1 : a->element->order > b->element->order ? -1 : 0;",
     "the last element with an id wins"),
    ("T-graph", "src/codec/svg/svg_graph.c", "      if (reports_missing(e->kind)) {", "      if (0) {", "a missing reference is not reported"),
    ("T-graph", "src/codec/svg/svg_graph.c", "        mark_cycle(diag, path[k]);", "        (void) diag;", "a gradient chain cycle is not marked"),
    ("T-graph", "src/codec/svg/svg_graph.c", "total = sat_add(t->subtree_size, segtree_query(&expansion_sum, lo[u], hi[u]));",
     "total = sat_add(1, segtree_query(&expansion_sum, lo[u], hi[u]));",
     "a use counts one element for its referent's whole subtree"),
    ("T-graph", "src/codec/svg/svg_graph.c", "total = sat_add(t->subtree_size, segtree_query(&expansion_sum, lo[u], hi[u]));",
     "total = sat_add(t->subtree_size, 0 * segtree_query(&expansion_sum, lo[u], hi[u]));",
     "a use does not count what the uses inside its referent instantiate"),
    ("T-graph", "src/codec/svg/svg_graph.c", "    if (u->href_target && u->expansion > limits->max_reference_expansion) {",
     "    if (u->href_target && u->expansion >= limits->max_reference_expansion) {", "a use exactly at the bound is refused"),
    ("T-graph", "src/codec/svg/svg_graph.c", " || inside > 0) {", " || inside < 0) {", "a use inside another use's referent is counted twice in the total"),
    ("T-graph", "src/codec/svg/svg_graph.c", "          if (loop) {\n            cyclic[m] = 1;\n          }", "          (void) loop;",
     "the members of a cycle of several uses are not marked"),
    ("T-graph", "src/codec/svg/svg_graph.c", "        bool loop = members > 1 || cyclic[u];", "        bool loop = cyclic[u];",
     "a component of several uses is not a cycle"),
    ("T-graph", "src/codec/svg/svg_graph.c", "        cyclic[i] = 1; /* a use of itself, or of an ancestor */", "        ;",
     "a use of its own ancestor is not a cycle"),
    ("T-cond", "src/codec/svg/svg_conditional.c", "  return ul == tl || tag[ul] == '-';", "  return 1;",
     "a language tag matches by any prefix"),
    ("T-cond", "src/codec/svg/svg_conditional.c", "    if (e == extension_count) {\n      return false;", "    if (0) {\n      return false;",
     "an extension the caller does not name evaluates true"),
    ("T-cond", "src/codec/svg/svg_conditional.c", "      return named > 0;", "      return named < SIZE_MAX;", "an empty requiredExtensions is true"),
    ("T-cond", "src/codec/svg/svg_conditional.c", "      if (is_switch_candidate(c->kind) && !(c->flags & GVEC_SVG_ELEMENT_COND_FALSE)) {",
     "      if (is_switch_candidate(c->kind)) {", "a switch selects a child whose conditions are false"),
    ("T-key", "src/codec/svg/svg_key.c", "  if (!id) {\n    for (int i = 0; i < 4; i++) {", "  if (0) {\n    for (int i = 0; i < 4; i++) {",
     "siblings of one kind get the same key"),
    ("T-dump", "src/codec/svg/svg_dump.c", "if (c >= 0x20 && c <= 0x7e && c != '\\\\' && c != '\"') {", "if (c >= 0x20 && c <= 0x7e) {",
     "the dump does not escape a quote or a backslash"),
    ("T-dump", "src/codec/svg/svg_dump.c", "  if (d.negative) {\n    put(w, \"-\", 1);\n  }", "",
     "the dump drops the sign of a number"),
    # The style of the document (C1 to C14, documentation/design.md).
    ("C3", "src/codec/svg/style/svg_instance.c", "context, target, use_instance, use_instance, use_instance->viewport_width,",
     "context, target, use_instance->parent, use_instance, use_instance->viewport_width,",
     "a use clone inherits from where it is written, not from the use"),
    ("C4", "src/codec/svg/style/svg_instance.c", "  context->style_options.presentation.table = &context->engine->reg.table;\n",
     "  context->style_options.presentation.table = &context->engine->reg.table;\n  context->style_options.presentation.unitless_lengths = false;\n",
     "a unitless number is not a length in an attribute"),
    ("C4", "src/codec/svg/style/svg_instance.c", "  context->style_options.presentation.table = &context->engine->reg.table;\n",
     "  context->style_options.presentation.table = &context->engine->reg.table;\n  context->style_options.sources = GMARK_CSS_STYLE_STYLE_ATTRIBUTE;\n",
     "presentation attributes are not read"),
    ("C4", "src/codec/svg/style/svg_instance.c", "  bool was = (context->once[kind][bit >> 3] & mask) != 0;", "  bool was = false;",
     "what is dropped is reported every time the style is read"),
    ("C6", "src/codec/svg/style/svg_get.c", "    return w;\n", "    return h;\n", "a percentage of a width is of the height"),
    ("C6", "src/codec/svg/style/svg_get.c", "(w * w + h * h) / 2.0", "(w * w + h * h) / 1.0", "the normalised diagonal is not halved"),
    ("C6", "src/codec/svg/style/svg_instance.c", "  if (usable_view_box(e, &box)) {", "  if (0 && usable_view_box(e, &box)) {",
     "the viewBox is not the basis of percentages"),
    ("C6", "src/codec/svg/style/svg_instance.c", "    if (instance->has_override_width) {", "    if (0) {",
     "a use's width does not size a symbol's viewport"),
    ("C6", "src/codec/svg/style/svg_instance.c", "  if (e->kind == GVEC_SVG_KIND_MARKER) {", "  if (0) {",
     "a marker does not establish a viewport"),
    ("C7", "src/codec/svg/style/svg_color.c",
     "        return refuse(context, where, 0, \"currentColor has no color to be the value of\");\n      }\n",
     "        return refuse(context, where, 0, \"currentColor has no color to be the value of\");\n      }\n      foreground(out, 1.0);\n      return GVEC_OK;\n",
     "currentColor is always the foreground"),
    ("C7", "src/codec/svg/style/svg_color.c", "  return dark && (!light || context->color_scheme == GVEC_COLOR_SCHEME_DARK);",
     "  return context->color_scheme == GVEC_COLOR_SCHEME_DARK;", "the preference decides the color scheme of a document that does not support dark"),
    ("C8", "src/codec/svg/style/svg_color.c", "gmath_pow(gmath_fabs(v), 2.4)", "gmath_pow(gmath_fabs(v), 2.2)",
     "the Rec. 2020 transfer function is wrong"),
    ("C9", "src/codec/svg/style/svg_transform.c", "        ops[i].v[0] *= instance->viewport_width;", "        ops[i].v[0] *= instance->viewport_height;",
     "a percentage translation is of the wrong side of the viewport"),
    ("C9", "src/codec/svg/style/svg_transform.c", "    if (r != GVEC_OK || gshgeom_map_compose(&result, &step, &result) != GSHGEOM_OK) {",
     "    if (r != GVEC_OK || gshgeom_map_compose(&step, &result, &result) != GSHGEOM_OK) {", "a transform list is composed in the wrong order"),
    ("C13", "src/codec/svg/style/svg_ua.c", "    out[n++] = \"transform-origin:0 0\";", "    ;",
     "an SVG element transforms about the center of its box and not about the origin"),
    ("C13", "src/codec/svg/style/svg_ua.c", '  case GVEC_SVG_KIND_DESC:\n', '  case GVEC_SVG_KIND_IMAGE:\n',
     "a defs element is displayed"),
    ("C13", "src/codec/svg/style/svg_ua.c", "instance->use && instance->parent == instance->use ?", "0 ?",
     "a symbol is not drawn when a use instantiates it"),
    ("C13", "src/codec/svg/style/svg_ua.c", "    out[n++] = \"overflow:hidden\";", "    ;", "a nested svg, a marker and a symbol do not clip"),
    ("C9", "src/codec/svg/style/svg_dash.c", "  if (n % 2 == 1) {", "  if (0) {", "an odd dash array is not repeated"),
    ("C9", "src/codec/svg/style/svg_paint.c",
     "     * the browsers draw none. */\n    if (has_fallback) {", "     * the browsers draw none. */\n    if (0) {",
     "a missing paint server does not take the fallback"),
    ("C10", "src/codec/svg/style/svg_refs.c", "  return c != 0 && c == context->component[to->order];", "  return c == UINT32_MAX && c == context->component[to->order];",
     "the reference that closes a cycle is not cut"),
    ("C11", "src/codec/svg/style/svg_instance.c", "  context->style_options.parse.max_input_bytes = context->limits.max_style_bytes;\n", "",
     "the bound of a style attribute is not applied"),
    ("C11", "src/codec/svg/style/svg_instance.c", "  context->style_options.parse.max_declarations = context->limits.max_declarations;\n", "",
     "the bound of declarations is not applied"),
    ("C3", "src/codec/svg/style/svg_instance.c", "      context->instances >= bound) {", "      context->instances > bound) {",
     "one instance past the bound is made"),
    ("C14", "src/codec/svg/style/svg_engine.c", "    if (e->viewport_width == w && e->viewport_height == h && e->color_scheme == scheme &&",
     "    if ((e->viewport_width == w || 1) && e->viewport_height == h && e->color_scheme == scheme &&", "an engine is shared by environments that differ in width"),
    ("C2", "src/codec/svg/style/svg_prop_tables.c",
     "{\"opacity\", GVEC_SVG_PT_NUMBER, GVEC_SVG_BASIS_NONE, GVEC_SVG_SOURCE_GENERATED, false, \"opacity\", NULL, NULL, NULL},",
     "{\"opacity\", GVEC_SVG_PT_NUMBER, GVEC_SVG_BASIS_NONE, GVEC_SVG_SOURCE_REGISTERED, true, \"opacity\", \"1\", \"<number>\", \"planted\"},",
     "a property the pin has is registered again"),
    ("C2", "src/codec/svg/style/svg_prop_tables.c", "GVEC_SVG_SOURCE_REGISTERED, true, \"color-rendering\", \"auto\",",
     "GVEC_SVG_SOURCE_GENERATED, true, \"color-rendering\", \"auto\",", "a property the pin lacks is taken to be the pin's"),
    ("C12", "src/codec/svg/style/svg_get.c", "    out_specified->important = entry.important;", "    out_specified->important = false;",
     "an important declaration is not said to be"),
    # The filter lowering (lower_filter.c): the primitives' fields, the inputs, the order of the wrappers, href, and the CSS functions.
    ("BXV1", "src/codec/svg/lower/lower_filter.c", "  if (ctx->subject == inst && !ctx->subject_box.empty) {\n", "  if (0) {\n",
     "a box's userSpaceOnUse filter percentages are read against the filter's own svg"),
    ("TNT1", "src/codec/svg/lower/lower_filter.c", "  if (kind == GVEC_SVG_KIND_FE_DISPLACEMENT_MAP && map_tainted) {\n", "  if (0) {\n",
     "a tainted displacement map still displaces"),
    ("HF1", W, "    mark_rendered(ctx, inst); /* a hidden element is rendered", "    (void) inst; /* a hidden element is rendered",
     "a hidden shape's filter is not applied"),
    ("HF2", "src/codec/svg/lower/lower_filter.c", "        divisor = usual;", "        b->invalid = true;", "a divisor of zero makes the element not rendered"),
    ("HF3", "src/codec/svg/lower/lower_filter.c", "      if (!has_light(el)) {", "      if (0 && !has_light(el)) {", "a lighting with no light is invalid"),
    ("HF4", "src/codec/svg/lower/lower_filter.c", "        freq[0] = freq[0] < 0 ? 0 : freq[0];", "        freq[0] = freq[0];", "a negative base frequency is kept"),
    ("F1", "src/codec/svg/lower/lower_filter.c", "      p->kind = GSHSCENE_FILTER_OFFSET;\n", "      p->kind = GSHSCENE_FILTER_FLOOD;\n", "an feOffset is lowered as a flood"),
    ("F2", W, "    ctx->opacity_moved = inst;\n", "", "the element's opacity group stays inside its filter, so it fades what the filter reads"),
    ("F3", "src/codec/svg/lower/lower_filter.c", "      v2[0] = v2[0] < 0 ? 0 : v2[0];\n",
     "      if (v2[0] < 0) {\n        b->invalid = true;\n        return GVEC_OK;\n      }\n",
     "a negative deviation makes the element not rendered instead of none in its direction"),
    ("H1", "src/codec/svg/style/svg_paint.c", "  *out = gvec_svg_in_place(e);", "  *out = true;", "a paint server inside a text is found"),
    ("H1", "src/codec/svg/style/svg_paint.c", "p->kind == GVEC_SVG_KIND_G && !effect)", "p->kind == GVEC_SVG_KIND_G && (!effect || 1))", "a clipPath in a g that is not displayed is found"),
    ("H1", "src/codec/svg/style/svg_paint.c", "    own = false;", "    own = true;", "a marker that says display: none is not found"),
    ("H1", "src/codec/svg/style/svg_paint.c", 'strcmp(display.keyword, "none") == 0) {\n      *out = false;', 'strcmp(display.keyword, "none") == 0) {\n      *out = true;',
     "a paint server in a defs that is not displayed is found"),
    ("PS1", TX, "      from = end;\n    }\n  }\n  add_text(t, span, text, n, from, n, preserve);", "      from = start;\n    }\n  }\n  add_text(t, span, text, n, from, n, preserve);", "the first letter is drawn twice"),
    ("PS2", TX, "    c->style = style;\n    while", "    while", "punctuation before a letter in another node is not first-letter text"),
    ("PS3", TX, "      t->line_end = t->count;", "      t->line_end = SIZE_MAX;", "a kept line feed does not end the first line"),
    ("PS4", FL, "  own.strut_style = t->line_root;", "  own.strut_style = 0;", "the box of an unwrapped first line is the text's"),
    ("PS5", FL, "  first.strut_style = rest ? t->line_root : 0;", "  first.strut_style = 0;", "the box of a wrapped first line is the text's"),
    ("PS6", FL, "rest->chars[from].source < t->chars[cut].source", "from < cut", "the lines after the first go on at the number of the character and not at what it was made from"),
    ("PS7", "src/codec/svg/style/svg_instance.c", "  *on_line = box->style;\n", "", "an element on the first line inherits as if it were not"),
    ("PS8", "src/codec/svg/style/svg_instance.c", "  return make_derived(context, box, box, text, GVEC_PSEUDO_FIRST_LETTER, out);", "  return make_derived(context, box, text, text, GVEC_PSEUDO_FIRST_LETTER, out);", "a first letter inherits from the text and not from the element it is in"),
    ("PS9", "src/codec/svg/lower/lower_walk.c", "  return a == b || (gvec_svg_instance_element(a)", "  return a == b || (false && gvec_svg_instance_element(a)", "a span is another group in the other reading of a wrapped text"),
    ("TX19", TX, "  t.capacity += t.capacity / 2 + 1;", "  t.capacity += 1;", "a text has room for one character to a byte"),
    ("S15", "src/codec/svg/lower/lower_walk.c", "  r = gvec_lw_background_layers(ctx, root, &box, group ? group : &ctx->root);", "  r = GVEC_OK;", "the images of the root's background are not drawn"),
    ("BB1", "src/codec/svg/lower/lower_walk.c", "{\"plus-lighter\", GSHSCENE_COMPOSITE_PLUS}", "{\"plus-lighter\", 0}", "plus-lighter is normal"),
    ("BB2", "src/codec/svg/lower/lower_walk.c", "root_element, width, height, group ? group : &ctx->root)", "root_element, width, height, &ctx->root)", "the layers of the root's background do not blend with its color"),
    ("WD1", "src/codec/svg/lower/lower_text.c", "parent && parent->bidi_override", "false", "a bidi-override does not hold the spans inside it"),
    ("WD2", "src/codec/svg/lower/lower_text.c", "    t.vertical = t.vertical_lr || gvec_lw_keyword_is(&mode, \"vertical-rl\");", "    t.vertical = t.vertical_lr;", "vertical text by a style sheet is horizontal"),
    ("HF9", "src/codec/svg/lower/lower_walk.c", "  if (!c.visible) {\n    mark_rendered(ctx, inst); /* as prepare()", "  if (false) {\n    mark_rendered(ctx, inst); /* as prepare()", "a hidden foreignObject with nothing in it has no result of its filter"),
    ("FI1", "src/codec/svg/lower/lower_filter.c", "region && i < b.count", "false && i < b.count", "a blurred filter() image fades at its edge"),
    ("FI2", "src/codec/svg/lower/lower_mask_layers.c", "    memmove(list + n, list, count * sizeof *list);\n    for (size_t i = 0; i < n; i++) {",
     "    for (size_t i = 0; i < n; i++) {", "the functions of a filter() around another are lost"),
    ("S15", "src/codec/svg/lower/lower_mask_layers.c", "GVEC_SVG_PROP_BACKGROUND_POSITION_X, GVEC_SVG_PROP_BACKGROUND_POSITION_Y,", "GVEC_SVG_PROP_BACKGROUND_POSITION_X, GVEC_SVG_PROP_COUNT,",
     "a background image is centered whatever its vertical position says"),
    ("P2", "src/codec/svg/style/svg_instance.c", "  if (context->document->fills_viewport || ", "  if (", "the document of an object has its own size in it"),
    ("A7", "src/codec/svg/animate/anim_doc.c", "a->kp[i] < a->kp[i - 1] ? -way : way", "way", "a paced motion back along the path goes forward"),
    ("F4", "src/codec/svg/lower/lower_filter.c", "    if (b.invalid || b.count == 0) {", "    if (b.invalid) {", "a filter with no primitive is not a filter that draws nothing"),
    ("F5", "src/codec/svg/lower/lower_filter.c", "    in->kind = GSHSCENE_FILTER_INPUT_SOURCE_ALPHA;\n    return GVEC_OK;\n  }\n  if (word_is(s, n, \"BackgroundImage\")",
     "    in->kind = GSHSCENE_FILTER_INPUT_SOURCE_GRAPHIC;\n    return GVEC_OK;\n  }\n  if (word_is(s, n, \"BackgroundImage\")", "SourceAlpha names the source graphic"),
    ("F6", "src/codec/svg/lower/lower_filter.c", "        p->transfer[c].intercept = text[0] == 'c' ? 0.5 - 0.5 * v : 0.0;", "        p->transfer[c].intercept = 0.0;", "contrast() has no intercept"),
    ("F8", "src/codec/svg/lower/lower_filter.c", "  p->color_space = GSHSCENE_FILTER_SPACE_SRGB; /* the functions work in sRGB */\n", "", "a filter function works in linearRGB"),
    # A filter on an element that paints nothing (lower_walk.c): the element is rendered, so its filtered group is drawn; one that is not rendered has none.
    ("F9", W, "    filter_content->content = true;\n", "    (void) filter_content;\n", "an element that paints nothing loses its filter, so a flood or a tile of one is not drawn"),
    ("F10", W, "if (filtered == GVEC_LW_FILTER_NODE && ctx->filter_rendered) {", "if (filtered == GVEC_LW_FILTER_NODE) {",
     "every filtered element has its group drawn, rendered or not (display none, opacity zero, a rect of no width)"),
    ("F11", W, "  if (geometry == GVEC_LW_GEOMETRY_PATH) {\n    mark_rendered(ctx, inst);", "  if (true) {\n    mark_rendered(ctx, inst);",
     "a shape of no geometry is rendered, so a rect of no width has a filtered result"),
    ("F13", W, "  ctx->filter_owner = saved_owner;\n  ctx->filter_rendered = saved_rendered;\n", "  ctx->filter_owner = saved_owner;\n  (void) saved_rendered;\n",
     "a child's filter forgets what its parent was: a parent that is rendered loses its group when the child is not"),
    ("F14", W, "  mark_rendered(ctx, inst);\n  gvec_lw_node * group;\n  bool skip;\n  r = opacity_group(ctx, gvec_svg_instance_element(inst), &c, &group, &skip);\n  if (r != GVEC_OK || skip) {\n    return r;\n  }\n  r = gvec_lw_children(",
     "  gvec_lw_node * group;\n  bool skip;\n  r = opacity_group(ctx, gvec_svg_instance_element(inst), &c, &group, &skip);\n  if (r != GVEC_OK || skip) {\n    return r;\n  }\n  r = gvec_lw_children(",
     "a group is not rendered when nothing is inside it, so an empty group has no filtered result"),
    ("F15", W, "  if (r == GVEC_OK) {\n    mark_rendered(ctx, inst);\n    r = gvec_lw_attach(ctx, TARGET(group, parent), use);", "  if (r == GVEC_OK) {\n    r = gvec_lw_attach(ctx, TARGET(group, parent), use);",
     "a use of an unpainted shape is not rendered, so its filter draws nothing"),
    ("FD1", "src/codec/svg/lower/lower_filter.c", "    double dev[2] = {len[2], len[2]};", "    double dev[2] = {len[2] / 2.0, len[2] / 2.0};",
     "the blur of a drop-shadow() is halved as if it were box-shadow's radius"),
    ("FD2", "src/codec/svg/lower/lower_filter.c", "    if (current) {\n      GVEC_Result cr = element_color(b, rgba);", "    if (current && !current) {\n      GVEC_Result cr = element_color(b, rgba);",
     "a drop-shadow() with no color, or with currentcolor, is black and not the element's color"),
    ("FD4", "src/codec/svg/lower/lower_filter.c", "      current = is_current_color(args + pos, end - pos);\n", "      current = false;\n",
     "a drop-shadow() whose first argument is currentcolor does not take the element's color"),
    ("FM1", "src/codec/svg/lower/lower_filter.c", "      if (merge_count == 0) { /* no feMergeNode", "      if (merge_count == 99) { /* no feMergeNode",
     "an feMerge with no nodes is not transparent black"),
    ("FM2", "src/codec/svg/lower/lower_filter.c", "            continue; /* a list that does not parse is no list: the function is the identity",
     "            b->invalid = true; return GVEC_OK; /* a list that does not parse is no list: the function is the identity",
     "a tableValues that does not parse makes the filter an error and not the identity"),
    ("FM3", "src/codec/svg/lower/lower_filter.c", "        if (lt->spot_exponent < 0) {\n          lt->spot_exponent = 1;", "        if (lt->spot_exponent < 0) {\n          return false;",
     "a spot light's negative specularExponent is an error and not the default"),
    ("FM4", "src/codec/svg/lower/lower_filter.c", "      *state = GVEC_LW_FILTER_NONE;\n      return GVEC_OK;\n    }\n    targets[k] = target;", "      *state = GVEC_LW_FILTER_ALL;\n      return GVEC_OK;\n    }\n    targets[k] = target;",
     "a url() that names no filter makes the element not rendered and does not ignore the chain"),
    ("FM5", "src/codec/svg/lower/lower_filter.c", ": x0 + b->region[2]; /* a size not given", ": b->region[0] + b->region[2]; /* a size not given",
     "an feImage's width not given runs to the region's edge and not the region's width from x"),
    ("TX1", "src/codec/svg/lower/lower_clip.c", "  if (gvec_svg_element_kind(e) == GVEC_SVG_KIND_TEXT) {\n    /* The box of the text is the cells",
     "  if (gvec_svg_element_kind(e) == GVEC_SVG_KIND_TEXT && !e) {\n    /* The box of the text is the cells",
     "a text has no box of its own for a filter in the units of its box, so it draws nothing"),
    ("TX2", "src/codec/svg/lower/lower_text.c", "    const double x1 = glyphs[g].cell_x1 - (along_y ? 0 : glyphs[g].trail);",
     "    const double x1 = glyphs[g].cell_x1 - 0 * (along_y ? 0 : glyphs[g].trail);", "the box of a text holds the letter-spacing after its last glyph"),
    ("TX3", "src/codec/svg/lower/lower_text.c", "    const double y1 = glyphs[g].cell_y1 - (along_y ? glyphs[g].trail : 0);",
     "    const double y1 = glyphs[g].cell_y1 - 0 * (along_y ? glyphs[g].trail : 0);", "the box of a vertical text holds the letter-spacing after its last glyph"),
    ("TX4", TS, "        if ((head == ch || out->sideways) && !of_cluster_before) {", "        if ((head == ch || out->sideways) && true) {",
     "a mark shaped as a glyph of its own turns about its own origin and not its base's"),
    ("TX5", "src/codec/svg/lower/lower_text.c", "          grow += extra; /* each glyph's advance takes the spacing", "          grow += 0 * extra; /* each glyph's advance takes the spacing",
     "the last glyph of a spaced textLength span takes none of the spacing, so the text after it starts early"),
    # the text layout is the paragraph layout's (design.md H21): what the lowering keeps of the call is the characters it gives, how it reads the glyphs back, and the limits
    ("PL1", TS, "  if (cp == 0x09 || cp == 0x0A || cp == 0x0D || cp == 0x2028 || cp == 0x2029) {", "  if (cp == 0x09 || cp == 0x0A || cp == 0x0D) {",
     "a line separator in text that is not wrapped is given to the paragraph layout as it is, which ends a line there"),
    ("PL2", TS, "  else if (st->trim_kind == TRIM_KEYWORDS) {", "  else if (false) {", "text-spacing-trim is not handed to the layout"),
    ("PL3", TS, "  const unsigned bits = st->autospace & (AUTOSPACE_IDEOGRAPH_ALPHA | AUTOSPACE_IDEOGRAPH_NUMERIC);", "  const unsigned bits = 0;",
     "text-autospace is not handed to the layout"),
    ("PL4", TS, "    if (!(st->size > 0 || (zero_counts && st->size == 0)) || st->size - st->size != 0 || (!wrap && t->chars[i].newline)) {\n      open_style = SIZE_MAX;", "    if (st->size < 0 || (!wrap && t->chars[i].newline)) {\n      open_style = SIZE_MAX;",
     "the characters of a size of nothing are in the paragraph, which takes room for them"),
    ("PL5", TS, "      spaced = spaced || (t->styles[t->chars[i].style].letter_spacing != 0 && !cursive(t->chars[i].cp));", "      spaced = spaced || false;",
     "letter-spacing does not keep the ligatures off"),
    ("PL6", TS, "    out->size_adjust.value = st->size_adjust;", "    out->size_adjust.value = 1.0;", "font-size-adjust asks for a ratio of one whatever it says"),
    ("PL7", TS, "        out->trail = pg->advance - pg->natural_advance;", "        out->trail = 0;", "the spacing after a glyph is not told apart from its advance"),
    ("PL8", TS, "  if (error->result == GLAYINLINE_ERR_LIMIT) {", "  if (false) {", "a text past the paragraph layout's range is refused as another kind of failure than a limit"),
    ("PL9", TS, "  if (error->result == GLAYINLINE_ERR_OOM || error->font.result == GFNT_ERR_OOM) {", "  if (false) {", "an allocation that fails in the paragraph layout is a refusal of the text and not out of memory"),
    ("PL10", TS, "        const size_t ch = run->hyphen ? shy_char : p->char_at[pg->cluster];", "        const size_t ch = from;", "every glyph is of the first character of the chunk"),
    ("PL11", TS, "    *pen_x = start_x + (end_along - along0) + ox;", "    *pen_x = start_x + (end_along - along0);",
     "the dx of the characters does not move the pen the text after them goes on from"),
    ("TL1", "src/codec/svg/lower/lower_text.c", "            if (q == k || d->start < tl->start", "            if (true || q == k || d->start < tl->start",
     "no descendant is found, so the spacing of an ancestor's textLength spreads a descendant's glyphs too"),
    ("TL2", "src/codec/svg/lower/lower_text.c", "        hi = glyphs[g].cell_x1 > hi ? glyphs[g].cell_x1 : hi;", "        hi = glyphs[g].cell_x1;",
     "the extent of a textLength is to the last glyph's end, not the greatest"),
    ("FN1", "src/codec/svg/style/svg_fonthooks.c", "    if (!advance_em(face, page.variation, cp, &em)) {", "    if (!advance_em(face, page.variation, cp, &em) || 1) {",
     "the advance of \"0\" is half an em whatever the face's is"),
    ("FN7", "src/codec/svg/style/svg_fonthooks.c", "style == GMARK_CSS_FONT_STYLE_OBLIQUE ? 2 : 0", "style == GMARK_CSS_FONT_STYLE_OBLIQUE ? 1 : 0",
     "a metric of an oblique text is read of the italic face"),
    ("FN5", "src/codec/svg/style/svg_fonthooks.c", "  if (!cp || (advance && set_upright(q, metric))) {", "  if (!cp) {",
     "an upright glyph's advance is read as the horizontal one"),
    ("FN6", "src/codec/svg/style/svg_fonthooks.c", "    em = (double) line.ascent / (double) upem;", "    em = (double) (line.ascent - 100) / (double) upem;",
     "the cap height of a face without one is not its ascent"),
    ("FN2", "src/codec/svg/style/svg_fonthooks.c", "(double) (line.ascent - line.descent + line.line_gap)", "(double) (line.ascent + line.line_gap)",
     "the normal line height leaves out the face's descent"),
    ("FN3", "src/codec/svg/lower/lower_walk.c", "fonted ? &hooks : NULL", "NULL",
     "the style's font units never ask the fonts"),
    ("FN4", "src/codec/svg/lower/lower_walk.c", "    hooks.reuse = parent && parent->style && !alone ? parent->style->engine : NULL;", "    (void) alone;\n    hooks.reuse = NULL;",
     "a nested document reads its text through an engine other than the one its parent's styles came from"),
    ("SF1", "src/codec/svg/lower/lower_walk.c", "  set.groups[0]->opacity = alpha; /* the opacity applies", "  set.groups[0]->opacity = 1; /* the opacity applies",
     "the opacity of a filtered span is not on its filter's group"),
    ("SF2", "src/codec/svg/lower/lower_text.c", "    if (b->empty || !gvec_lw_instance_within(laid.pieces[i].inst, span)) {", "    if (b->empty) {",
     "the box of a span holds the glyphs of the whole text"),
    ("SF3", "src/codec/svg/lower/lower_text.c", "          gl->placed = true;", "          gl->placed = false;",
     "the box of a glyph on a path is its cell along the line, unplaced"),
    ("SF4", "src/codec/svg/lower/lower_walk.c", "    else if (filtered) {\n      *abandon = true;", "    else if (filtered && false) {\n      *abandon = true;",
     "a filtered span inside a filtered span is filtered inside the outer one's filter, which is not measured, and is not refused"),
    ("SO3", "src/codec/svg/lower/lower_text.c", "          if (glyphs[ga0].cell_x0 == glyphs[gb0 - 1].cell_x1) {\n            continue;",
     "          if (0) {\n            continue;", "the stroke of a text decoration of no width is drawn"),
    ("SO2", "src/codec/svg/lower/lower_text.c", "    if (!starts[i]) {\n      t->chars[i].has_x = t->chars[i].has_y = false;",
     "    if (!starts[i]) {", "a mark is placed by the value of the list that is its own, apart from its base"),
    ("SO1", "src/codec/svg/lower/lower_walk.c", "    if (filter.reference_count != 0 || alpha < 1) {\n",
     "    if (filter.reference_count != 0 || (alpha < 1 && s == piece)) {\n", "the opacity of a span does not reach the spans inside it"),
    ("FT1", "src/codec/svg/lower/lower_filter.c", "      p->sx = freq[0] / b->map.a;\n      p->sy = freq[1] / b->map.d;\n",
     "      p->sx = freq[0];\n      p->sy = freq[1] / b->map.d;\n", "a turbulence's x frequency is not divided by the map's scale"),
    ("FT2", "src/codec/svg/lower/lower_filter.c", "      p->sx = freq[0] / b->map.a;\n      p->sy = freq[1] / b->map.d;\n",
     "      p->sx = freq[0] / b->map.a;\n      p->sy = freq[1];\n", "a turbulence's y frequency is not divided by the map's scale"),
    ("FT3", "src/codec/svg/lower/lower_filter.c", "      p->sx = freq[0] / b->map.a;\n      p->sy = freq[1] / b->map.d;\n",
     "      p->sx = freq[0] / b->map.d;\n      p->sy = freq[1] / b->map.a;\n", "a turbulence's frequencies are divided by the other axis's scale"),
    ("FT4", "src/codec/svg/lower/lower_filter.c", "      p->dx = b->map.e;\n      p->dy = b->map.f;\n",
     "      p->dy = b->map.f;\n", "a turbulence's origin has no x"),
    ("FT5", "src/codec/svg/lower/lower_filter.c", "      p->dx = b->map.e;\n      p->dy = b->map.f;\n",
     "      p->dx = b->map.e;\n", "a turbulence's origin has no y"),
    ("FT6", "src/codec/svg/lower/lower_filter.c", "      p->dx = b->map.e;\n      p->dy = b->map.f;\n",
     "      p->dx = b->map.f;\n      p->dy = b->map.e;\n", "a turbulence's origin is transposed"),
    ("FT8", "src/codec/svg/lower/lower_filter.c", "      if (b->map.a <= 0 || b->map.d <= 0) { /* a quarter turn has a == 0 */\n",
     "      if (b->map.d <= 0) { /* a quarter turn has a == 0 */\n", "a turbulence under a mirror in x is lowered"),
    ("FT9", "src/codec/svg/lower/lower_filter.c", "      if (b->map.a <= 0 || b->map.d <= 0) { /* a quarter turn has a == 0 */\n",
     "      if (b->map.a <= 0) { /* a quarter turn has a == 0 */\n", "a turbulence under a mirror in y is lowered"),
    # Images (lower_image.c, lower_image_file.c, the image primitive of lower_filter.c, the boxes): sizes, the clip, the decoders' limits, the resource policy.
    ('IM1', 'src/codec/svg/lower/lower_image.c', '    *width = *height * iw / ih;\n', '    *width = *height * ih / iw;\n',
     'an image sized by its height alone takes the inverse of its aspect ratio'),
    ('IM2', W, '  if (clips && g.par.align != GVEC_SVG_ALIGN_NONE && g.par.slice) {\n', '  if (clips && g.par.align != GVEC_SVG_ALIGN_NONE) {\n',
     'a meet is clipped to the viewport as a slice is'),
    ('IM3', W, '  const bool clips = !(gvec_lw_keyword_is(&overflow, "visible") || gvec_lw_keyword_is(&overflow, "auto"));\n  GSHGEOM_Map placed;\n', '  const bool clips = true;\n  GSHGEOM_Map placed;\n',
     'overflow: visible still clips a slice'),
    ('IM4', 'src/codec/svg/lower/lower_image.c', '  if ((gw && !(w > 0)) || (gh && !(h > 0))) {\n', '  if ((gw && w < 0) || (gh && h < 0)) {\n',
     'an image of width zero is drawn (as a fit into nothing) instead of disabling the element'),
    ('IM5', 'src/codec/svg/lower/lower_image.c', '  if (n >= 2 && b[0] == 0x1f && b[1] == 0x8b) {\n    return true;\n  }\n', '  if (n >= 2 && b[0] == 0x1f && b[1] == 0x8b) {\n    return false;\n  }\n',
     'a compressed SVG image is sent to the raster decoders'),
    ('IM6', 'src/codec/svg/lower/lower_image.c', "  return i < n && b[i] == '<';\n", "  return i < n && b[i] == '<' && i == 0;\n",
     'markup after a byte order mark or white space is not taken for an SVG document'),
    ('IM7', 'src/codec/svg/lower/lower_image.c', '    *magnify = *minify = GSHSCENE_IMAGE_FILTER_NEAREST;\n', '    *magnify = GSHSCENE_IMAGE_FILTER_NEAREST;\n',
     'optimizeSpeed minifies with the smooth filter'),
    ('IM8', 'src/codec/svg/lower/lower_image.c', '    *magnify = GSHSCENE_IMAGE_FILTER_LINEAR;\n', '    *magnify = GSHSCENE_IMAGE_FILTER_CUBIC;\n',
     'smooth magnifies with the cubic filter'),
    ('IM9', 'src/codec/svg/lower/lower_image.c', '  ctx->image_decoded += decoded;\n', '',
     'the decoded bytes of an image are never counted against the budget'),
    ('IM10', 'src/codec/svg/lower/lower_image.c', '    if (entries[i].element == e && entries[i].as_stored == as_stored) {\n', '    if (entries[i].element == NULL && e && entries[i].as_stored == as_stored) {\n',
     'an image drawn twice is decoded twice'),
    ('IM11', 'src/codec/svg/lower/lower_image.c', '(uint64_t) width * (uint64_t) height > (uint64_t) limits->max_image_pixels ||', '(uint64_t) width * (uint64_t) height >= (uint64_t) limits->max_image_pixels ||',
     'an image of exactly max_image_pixels is refused'),
    ('IM12', 'src/codec/svg/lower/lower_image.c', '    size_t capacity = bound < limits->max_image_bytes ? bound : limits->max_image_bytes;\n', '    size_t capacity = bound;\n',
     'a data: URI larger than max_image_bytes is read'),
    ('IM13', 'src/codec/svg/lower/lower_image.c', '  const GVEC_Svg_Attribute * a = gvec_svg_element_find_attribute(e, "href");\n  return a ? a : gvec_svg_element_find_attribute(e, "xlink:href");\n', '  const GVEC_Svg_Attribute * a = gvec_svg_element_find_attribute(e, "xlink:href");\n  return a ? a : gvec_svg_element_find_attribute(e, "href");\n',
     'xlink:href takes precedence over href'),
    ('IM14', 'src/codec/svg/lower/lower_image.c', '  if (g == GIMG_ERR_LIMIT) {\n    *state = GVEC_LW_IMAGE_REFUSED;\n    result = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, "the image is larger than max_image_pixels or max_image_decoded_bytes allows");', '  if (g == GIMG_ERR_LIMIT) {\n    *state = GVEC_LW_IMAGE_NOTHING;\n    result = GVEC_OK;',
     "a decoder's limit is a broken image rather than a refusal"),
    ('IM15', 'src/codec/svg/lower/lower_image_file.c', "    if (c == 0 || c < 0x20 || c == 0x7f || c == '\\\\') {\n", '    if (c == 0 || c < 0x20 || c == 0x7f) {\n',
     'a backslash in a reference is followed'),
    ('IM16', 'src/codec/svg/lower/lower_image_file.c', '  if (root->abs != path->abs || root->count > path->count) {\n', '  if (root->count > path->count) {\n',
     'an absolute path is inside a relative root'),
    ('IM17', 'src/codec/svg/lower/lower_image_file.c', 'path_c.count == root_c.count) {\n', 'false) {\n',
     'the root itself is a file inside it'),
    ('IM18', 'src/codec/svg/lower/lower_image_file.c', "  if (decoded[0] == '/') {\n", '  if (false) {\n',
     'an escaped slash makes a path from the base'),
    ('IM19', 'src/codec/svg/lower/lower_image_file.c', "  return file[n] == '/';\n", '  return true;\n',
     "a directory whose name begins with the root's is inside it"),
    ('IM20', 'src/codec/svg/lower/lower_image_file.c', '  if (used > max_bytes) {\n', '  if (used > max_bytes + 1) {\n',
     'a file one byte over max_image_bytes is read'),
    ('IM21', 'src/codec/svg/lower/lower_image_file.c', "  if (has_scheme(reference, n) || (n >= 2 && reference[0] == '/' && reference[1] == '/')) {\n", '  if (has_scheme(reference, n)) {\n',
     'a network-path reference is a path'),
    ('IM22', 'src/codec/svg/lower/lower_filter.c', '  p->kind = GSHSCENE_FILTER_IMAGE;\n  p->image = image.resource;\n', '  p->kind = GSHSCENE_FILTER_FLOOD;\n  p->image = image.resource;\n',
     'an feImage is lowered as a flood'),
    ('IM23', 'src/codec/svg/lower/lower_filter.c', ': x0 + b->region[2]; /* a size not given', ': b->region[2]; /* a size not given',
     'a viewport with no width given runs to the width of the region, not to its right edge'),
    ('IM24', 'src/codec/svg/lower/lower_filter.c', '    if (target) {\n      return element_primitive(b, el, p, target, sub);', '    if (0 && target) {\n      return element_primitive(b, el, p, target, sub);',
     'an feImage of an element of the document is an empty result'),
    ('IM25', 'src/codec/svg/lower/lower_filter.c', '!gvec_lw_compose(&b->local, &placed, &p->placement)) {\n', '(p->placement = placed, 0)) {\n',
     "the image's placement is not put through the element's map"),
    ('IM26', CL, '    const bool image_leaf = ck == GVEC_SVG_KIND_IMAGE;\n', '    const bool image_leaf = false;\n',
     'a group that holds an image has no box'),
    ('IM27', CL, '  if (gvec_svg_element_kind(e) == GVEC_SVG_KIND_IMAGE) {\n    GSHGEOM_Map identity;\n    bool ok;\n', '  if (false) {\n    GSHGEOM_Map identity;\n    bool ok;\n',
     'an image has no box of its own for a mask or a filter'),
    ('IM29', 'src/codec/svg/style/svg_prop_tables.c', 'auto | optimizeSpeed | optimizeQuality | smooth | high-quality | crisp-edges | pixelated', 'auto | smooth | high-quality | crisp-edges | pixelated',
     'the SVG keywords of image-rendering are not read'),
    ('RS1', 'src/codec/svg/svg_resource.c', "            while (k > 0 && b.path[k - 1] != '/') {\n              k--;\n            }", "            while (k > 0 && b.path[k - 1] != '/' && 0) {\n              k--;\n            }",
     'a reference is merged with the whole base path, its file name kept'),
    ('RS2', 'src/codec/svg/svg_resource.c', "      if (count > 0 && !(len[count - 1] == 2 && flat[start[count - 1]] == '.' && flat[start[count - 1] + 1] == '.' && !rooted)) {\n        count--;", "      if (count > 0 && !(len[count - 1] == 2 && flat[start[count - 1]] == '.' && flat[start[count - 1] + 1] == '.' && !rooted)) {\n        ;",
     'a `..` segment removes nothing'),
    ('RS3', 'src/codec/svg/svg_resource.c', '      else if (!rooted) {\n        start[count] = i;', '      else if (0) {\n        start[count] = i;',
     'a `..` with nothing above it in a relative path is dropped, so the reference names something else'),
    ('RS4', 'src/codec/svg/svg_resource.c', '  (void) gvec_res_fragment(reference, &before);', '  before = strlen(reference);',
     'the fragment is passed to the resolver as part of the reference'),
    ('RS5', 'src/codec/svg/svg_resource.c', '  gvec_res_entry * known = find(state, kind, url);', '  gvec_res_entry * known = NULL;',
     'a reference is asked again each time it is named'),
    ('RS6', 'src/codec/svg/svg_resource.c', '    if (state->entries[i]->kind == kind && strcmp(', '    if ((state->entries[i]->kind | kind) != 0 && strcmp(',
     'the cache ignores the kind: a url asked as an image answers a style sheet'),
    ('RS7', 'src/codec/svg/svg_resource.c', '  if (state->calls >= state->max_count) {', '  if (state->calls > state->max_count) {',
     'one resolver call past max_resources is made'),
    ('RS8', 'src/codec/svg/svg_resource.c', '  if (depth > state->max_depth) {', '  if (depth > state->max_depth + 1) {',
     'a reference one level past max_resource_depth is asked'),
    ('RS9', 'src/codec/svg/svg_resource.c', '    if (reply.size > cap) {\n      entry->outcome = GVEC_RES_TOO_BIG;', '    if (0) {\n      entry->outcome = GVEC_RES_TOO_BIG;',
     'an answer longer than the limit is copied'),
    ('RS10', 'src/codec/svg/svg_resource.c', '    else if (reply.size > 0 && !reply.bytes) {', '    else if (0) {',
     'a size with no bytes is read from address zero'),
    ('RS11', 'src/codec/svg/svg_resource.c', '  if (cap > state->max_bytes) {\n    cap = state->max_bytes;\n  }', '',
     'max_resource_bytes does not lower the limit of a kind'),
    ('RS12', 'src/codec/svg/svg_resource.c', '  return value > ceiling ? ceiling : value;', '  (void) ceiling;\n  return value;',
     'a limit above its ceiling is taken as given'),
    ('RS13', 'src/codec/svg/svg_resource.c', '  if (value == 0) {\n    return fallback;', '  if (value == 1) {\n    return fallback;',
     'zero does not select the default of a resolver limit'),
    ('RS14', 'src/codec/svg/svg_resource.c', '  case GVEC_RESOURCE_OOM:\n    entry_free(state->allocator, entry);\n    return GVEC_ERR_OOM;', '  case GVEC_RESOURCE_OOM:\n    entry->outcome = GVEC_RES_FAILED;\n    break;',
     'a resolver that is out of memory is a failure to find'),
    ('RS15', 'src/codec/svg/svg_resource.c', '    entry->outcome = GVEC_RES_REFUSED;', '    entry->outcome = GVEC_RES_NOT_FOUND;',
     'a refusal by the resolver is taken for a missing resource'),
    ('RS16', 'src/codec/svg/svg_resource.c', '  if (!gvec_res_enabled(state)) {\n    *out_outcome = GVEC_RES_NO_RESOLVER;', '  if (0) {\n    *out_outcome = GVEC_RES_NO_RESOLVER;',
     'a lowering with no resolver calls a null function'),
    ('RS17', 'src/codec/svg/svg_resource.c', '  if (has_auth) {\n    put(&t, "//", 2);', '  if (0) {\n    put(&t, "//", 2);',
     'the authority of a resolved URL is lost'),
    ('RS18', 'src/codec/svg/svg_resource.c', '        if (r.has_query) {\n          query = r.query;', '        if (0) {\n          query = r.query;',
     "an empty-path reference with a query keeps the base's query"),
    ('RS19', 'src/codec/svg/svg_resource.c', '    entry->media_type[n] = 0;\n        }\n      }\n', '    entry->media_type[n] = 0;\n        }\n        entry->media_type[0] = 0;\n      }\n',
     'the media type is lost'),
    ('RS20', 'src/codec/svg/style/svg_sheet.c', '  if (request->has_scope) {', '  if (false) {',
     'an import with a scope condition is fetched and applied unscoped'),
    ('RS21', 'src/codec/svg/style/svg_sheet.c', 'media.prefers_color_scheme = context->color_scheme == GVEC_COLOR_SCHEME_DARK ? GMARK_CSS_MQ_SCHEME_DARK : GMARK_CSS_MQ_SCHEME_LIGHT;', 'media.prefers_color_scheme = GMARK_CSS_MQ_SCHEME_LIGHT; media.viewport.width = 5;',
     'the media of an import and of a rule are answered for a viewport of 5'),
    ('RS22', 'src/codec/svg/style/svg_sheet.c', '  const char * base = frame->url ? frame->url : context->base;', '  const char * base = context->base;',
     'an import in an imported sheet is resolved against the document, not the sheet'),
    ('RS23', 'src/codec/svg/style/svg_sheet.c', '      context->res_depth + frame->depth + 1, &outcome, &entry);', '      context->res_depth + frame->depth, &outcome, &entry);',
     'an import does not count its own level'),
    ('RS24', 'src/codec/svg/style/svg_sheet.c', '    if (f->url && strcmp(f->url, entry->url) == 0) {', '    if (f->url && strcmp(f->url, entry->url) == 0 && 0) {',
     'a sheet that imports itself is not a cycle'),
    ('RS25', 'src/codec/svg/style/svg_sheet.c', 'media.prefers_color_scheme = context->color_scheme == GVEC_COLOR_SCHEME_DARK ? GMARK_CSS_MQ_SCHEME_DARK : GMARK_CSS_MQ_SCHEME_LIGHT;', 'media.prefers_color_scheme = GMARK_CSS_MQ_SCHEME_LIGHT;',
     'a media condition on the color scheme is answered as light whatever the document prefers'),
    ('RS40', 'src/codec/svg/style/svg_sheet.c', 'gmark_css_media_environment_default(&context->engine->env);', 'gmark_css_media_environment_default(NULL);',
     'a media condition is answered for a 1280 by 800 screen whatever the viewport is'),
    ('CL1', 'src/codec/svg/style/svg_color.c', '  xyz[0] = x * 0.3457 / 0.3585;', '  xyz[0] = x;', 'CIE Lab is not taken to the D50 white'),
    ('CL2', 'src/codec/svg/style/svg_color.c', '  xyz[0] = 1.2268798758459243 * lms[0] - 0.5578149944602171 * lms[1]', '  xyz[0] = 1.2268798758459243 * lms[0] + 0.5578149944602171 * lms[1]', 'Oklab is taken to XYZ with a wrong sign'),
    ('CL3', 'src/codec/svg/style/svg_color.c', '    v2 = chroma * gmath_sin(h);', '    v2 = chroma * gmath_cos(h);', 'a polar color takes its b from the cosine'),
    ('CL4', 'src/codec/svg/style/svg_color.c', '  s.current = v && v->kind == GMARK_CSS_VAL_COLOR ? v->color : NULL;', '  s.current = NULL;', 'currentcolor inside a mix is not the color of the element'),
    ('CL5', 'src/codec/svg/style/svg_color.c', '  const GMARK_CSS_Color * replaced;\n  if (!subst_color(&s, c, 0, &replaced)) {', '  const GMARK_CSS_Color * replaced = c;\n  if (false && !subst_color(&s, c, 0, &replaced)) {', 'currentcolor in a mix is left in it'),
    ('CU1', 'src/codec/svg/lower/lower_clip.c', '        memcmp(m->seen, c->seen, c->seen_count * sizeof m->seen[0]) == 0 && memcmp(&m->space, space, sizeof *space) == 0) {', '        memcmp(m->seen, c->seen, c->seen_count * sizeof m->seen[0]) == 0 && ((void) space, 1)) {', 'a clip worked out in one space is used for another'),
    ('CU2', 'src/codec/svg/lower/lower_clip.c', '(!m->uses_subject || m->subject == subject)', '((void) subject, true)', 'a clip in the units of a box is worked out once for every subject'),
    ('BX1', 'src/codec/svg/lower/lower_clip.c', 'const GVEC_Svg_Element * chosen = switch_leaf ? gvec_svg_element_switch_selected(child) : NULL;', 'const GVEC_Svg_Element * chosen = NULL;', 'the box of a switch takes in every child, not the one it draws'),
    ('BX2', 'src/codec/svg/lower/lower_clip.c', '  if (state != 0 || !gvec_lw_compose(placed, &inner, &moved)) {', '  if (state != 0 || !gvec_lw_compose(placed, placed, &moved)) {', 'the box of a viewport leaves out its viewBox map'),
    ('TD9', 'src/codec/svg/lower/lower_text.c', '    r = record_decoration(t, chain[k], root.style, 0, t->count);', '    r = record_decoration(t, chain[k], root.style, 0, t->count);\n    t->decors[t->decor_count ? t->decor_count - 1 : 0].inst = inst;', 'a decoration declared by an ancestor of the text is painted with the text\'s own paint'),
    ('CP1', 'src/codec/svg/lower/lower_clip.c', '    if (!place_on_box(&map, &box, &map)) {\n      *refused = true;', '    if (false && !place_on_box(&map, &box, &map)) {\n      *refused = true;',
     "a clip in the units of the box, on a clip's shape, is not placed on the box"),
    ('CP2', 'src/codec/svg/lower/lower_clip.c', '    r = subject_box(c, subject, &box, &all, refused);', '    r = subject_box(c, c->inst, &box, &all, refused);',
     "a clip in the units of the box, on a clip's shape, is placed on the box of the clipped element"),
    ('CP3', 'src/codec/svg/lower/lower_clip.c', '  r = inst_clip_dnf(c, clip_inst, subject, space, depth, subject, &nested, &nests, refused);', '  r = inst_clip_dnf(c, clip_inst, clip_inst, space, depth, subject, &nested, &nests, refused);',
     'a basic shape on a clipPath is measured against the clipPath, not the element it clips'),
    ('CP4', 'src/codec/svg/lower/lower_clip.c', '    own_inst = ch->own_inst;', '    own_inst = NULL;',
     'a text in a clip is not cut by its own clip-path'),
    ('CP5', 'src/codec/svg/lower/lower_clip.c', '    return add_union(c, list, &union_base, shapes, state); /*', '    (void)union_base; return add_union(c, list, &map, shapes, state); /*',
     'the only shape of a clip, with a basic shape, is placed by a map that holds its transform twice'),
    ('CP6', 'src/codec/svg/lower/lower_clip.c', '  if (gshgeom_map_translate(2, shape.ox, shape.oy, 0, &moved) != GSHGEOM_OK || !gvec_lw_compose(space, &moved, &one->map)) {', '  if (gshgeom_map_translate(2, shape.ox, 0, 0, &moved) != GSHGEOM_OK || !gvec_lw_compose(space, &moved, &one->map)) {',
     "the path of a basic shape on a clip's shape does not begin at its box's top"),
    ('BS1', 'src/codec/svg/lower/lower_basic_shape.c', '    sides[1] = sides[3] = across;', '    sides[1] = sides[3] = sides[0];',
     'a single inset value takes its left and right of the height'),
    ('BS2', 'src/codec/svg/lower/lower_basic_shape.c', "      *w++ = horizontal ? (by ? 'h' : 'H') : (by ? 'v' : 'V');", "      *w++ = horizontal ? 'H' : 'V';",
     'a shape() hline or vline by is an absolute move'),
    ('BS4', 'src/codec/svg/lower/lower_basic_shape.c', '    ctx->box_stroke = kind == BOX_STROKE;', '    ctx->box_stroke = false;',
     'the stroke box of a group leaves out the strokes'),
    ('SC1', 'src/codec/svg/style/svg_color.c', ' ? system_colors[i].dark : system_colors[i].light;', ' ? system_colors[i].light : system_colors[i].dark;',
     'a system color of the dark scheme is the light one'),
    ('SC2', 'src/codec/svg/style/svg_color.c', '{"accentcolor", 0x0075ffffu, 0x0075ffffu},', '{"accentcolor", 0x0175ffffu, 0x0075ffffu},',
     'AccentColor is a different blue'),
    ('AL1', 'src/codec/svg/lower/lower_text.c', 'snprintf(name, sizeof name, "ss%02u", (unsigned) v->values[k]);', 'snprintf(name, sizeof name, "cv%02u", (unsigned) v->values[k]);',
     'a styleset asks for a character variant'),
    ('AL2', 'src/codec/svg/lower/lower_text.c', 'type = GMARK_CSS_FEATURE_STYLISTIC, tag = "salt";', 'type = GMARK_CSS_FEATURE_STYLISTIC, tag = "swsh";',
     'stylistic() asks for a swash'),
    ('AL3', 'src/codec/svg/style/svg_sheet.c', '  if (context->atrules) {\n    /* The at-rules the style layer reads', '  if (false) {\n    /* The at-rules the style layer reads',
     'the @font-feature-values of the sheets are not collected'),
    ('AL4', 'src/codec/svg/lower/lower_text.c', 'st->families[f], strlen(st->families[f]));', 'st->families[f], 0);',
     'the feature values of a family are looked up by an empty name'),
    ('SB1', 'src/codec/svg/lower/lower_clip.c', '    *box = grown;\n', '    (void) grown;\n',
     'the stroke box is the fill box, the outline of the stroke is not taken in'),
    ('SB2', 'src/codec/svg/lower/lower_clip.c', '      scaled.m[i][j] *= SCALE;', '      scaled.m[i][j] *= 1;',
     'the outline is read at the wrong scale'),
    ('SC3', 'src/codec/svg/style/svg_color.c', '  if (s->context && system_rgba(s->context, s->instance, c, system)) {', '  if (false && s->context && system_rgba(s->context, s->instance, c, system)) {',
     'a system color in a mix is left to the engine, which cannot compute it'),
    ('PF1', 'src/codec/svg/style/svg_profile.c', 'GCOL_CMYK_POLARITY_REFLECTION', 'GCOL_CMYK_POLARITY_INK',
     'a CMYK profile reads 0 as full ink'),
    ('PF2', 'src/codec/svg/style/svg_profile.c', '  dst.transfer = GCOL_TRANSFER_LINEAR;\n', '  dst.transfer = GCOL_TRANSFER_SRGB;\n',
     'a profile color is converted to a curve the solid paint does not carry it in'),
    ('PF3', 'src/codec/svg/style/svg_color.c', '      if (c->space == GMARK_CSS_SPACE_CUSTOM) {\n        return profile_color(', '      if (false) {\n        return profile_color(',
     'a color in a custom space is refused'),
    ('MC1', 'src/codec/svg/style/svg_refs.c', '        else if (state[target] == 0) {\n          state[target] = 1;', '        else if (false) {\n          state[target] = 1;',
     'a marker named from another is not walked from there, so its content keeps what only the walk through the first cuts'),
    ('MC2', 'src/codec/svg/style/svg_paint.c', 'marker ? gvec_svg_marker_reference_cut(context, instance, out->target) : gvec_svg_reference_cut', 'marker ? false : gvec_svg_reference_cut',
     'a reference that closes a cycle of markers is not cut'),
    ('EP1', 'src/codec/svg/lower/lower_external.c', '  return found ? found : ctx;', '  (void)found; return ctx;',
     'an element of another document is read through the context of the document that names it'),
    ('EP2', 'src/codec/svg/lower/lower_walk.c', '    gvec_svg_style_set_external(ctx->style, gvec_lw_external_property, ctx);', '    gvec_svg_style_set_external(ctx->style, NULL, ctx);',
     'a url that names another document is never asked of the resolver for a property'),
    ('EP4', 'src/codec/svg/lower/lower_marker.c', '  const GVEC_Svg_Instance * inst = gvec_svg_instance_root(owner->style);', '  const GVEC_Svg_Instance * inst = gvec_svg_instance_root(ctx->style);',
     'a marker of another document is made down from the root of the document that names it'),
    ('RS26', 'src/codec/svg/style/svg_sheet.c', '  sheet_frame inner = {frame, context, frame->element, entry->url, frame->depth + 1, false};', '  sheet_frame inner = {frame, context, frame->element, NULL, frame->depth + 1, false};',
     'an imported sheet does not know its own url'),
    ('RS27', 'src/codec/svg/style/svg_sheet.c', '  case GVEC_RES_TOO_BIG:\n    why = "an imported style sheet is longer than the limit allows";\n    break;', '  case GVEC_RES_TOO_BIG:\n    break;',
     'an imported sheet longer than the limit is read'),
    ('RS28', 'src/codec/svg/style/svg_sheet.c', '  if (!context->res || !gvec_res_enabled(context->res)) {', '  if (!context->res) {',
     'an import with no resolver asks a null function'),
    ('RS29', 'src/codec/svg/lower/lower_image.c', '  if (gvec_res_enabled(ctx->res)) {\n    *borrowed = true;', '  if (0) {\n    *borrowed = true;',
     'the resolver is not asked for an image'),
    ('RS30', 'src/codec/svg/lower/lower_image.c', '  if (!borrowed) {\n    gvec_free(ctx->allocator, bytes);', '  if (1) {\n    gvec_free(ctx->allocator, bytes);',
     "the cache's bytes of an image are freed by the image"),
    ('RS31', 'src/codec/svg/lower/lower_image.c', '  *svg = is_svg_document(entry->bytes, entry->size, entry->media_type);', '  *svg = false;',
     'an SVG image from the resolver is decoded as a raster'),
    ('RS32', 'src/codec/svg/lower/lower_image.c', 'ctx->store, NULL, ctx, uri, true);', 'ctx->store, NULL, ctx, uri ? NULL : NULL, true);',
     'the size of an SVG image is read without its url'),
    ('RS33', 'src/codec/svg/lower/lower_walk.c', '    ctx->res_depth = parent->res_depth + 1;', '    ctx->res_depth = 0;',
     'a document loaded through the resolver is at depth zero'),
    ('RS34', 'src/codec/svg/lower/lower_walk.c', '    ctx->style->res_depth = ctx->res_depth;', '    ctx->style->res_depth = 0;',
     "a nested document's imports start at depth one"),
    ('RS35', 'src/codec/svg/lower/lower_walk.c', '  r = gvec_lw_begin_in(nested, document, ctx->options, ctx->store, ctx->diagnostics, ctx, image->uri, true);', '  r = gvec_lw_begin_in(nested, document, ctx->options, ctx->store, ctx->diagnostics, ctx, NULL, true);',
     "the drawing of an SVG image resolves its references against the document's base"),
    ('RS36', 'src/codec/svg/lower/lower_walk.c', '  if (r == GVEC_OK && usable && external && (pieces[0].paint.kind', '  if (r == GVEC_OK && usable && 0 && (pieces[0].paint.kind',
     "a paint server of the using document fills the other document's element"),
    ('RS37', 'src/codec/svg/lower/lower_walk.c', '        r = gshgeom_map_identity(2, &identity) == GSHGEOM_OK ? lw_element(external, clone, &identity, use) : GVEC_ERR_INTERNAL;', '        r = gshgeom_map_identity(2, &identity) == GSHGEOM_OK ? lw_element(ctx, clone, &identity, use) : GVEC_ERR_INTERNAL;',
     'the element of another document is walked by the using document: its sheets and ids are the wrong ones'),
    ('RS38', 'src/codec/svg/lower/lower_external.c', '    if (up->external_use == use) {', '    if (0) {',
     'documents that name one another recurse to the depth limit'),
    ('RS39', 'src/codec/svg/lower/lower_external.c', '  if (res->instantiations >= res->max_instances) {\n    return gvec_lw_refuse(ctx, use,', '  if (res->instantiations > res->max_instances) {\n    return gvec_lw_refuse(ctx, use,',
     'one instantiation past max_resource_instances is made'),
    ('RS40', 'src/codec/svg/lower/lower_external.c', '  nested->context = ctx->context;', '  (void) ctx->context;',
     "the use's context-fill is not the other document's"),
    ('RS41', 'src/codec/svg/lower/lower_external.c', "    if (c == '%') {", '    if (0) {',
     'a percent-escape in a fragment is not decoded'),
    ('RS42', 'src/codec/svg/lower/lower_external.c', '  if (!fragment || !fragment[0]) {', '  if (0) {',
     'a use of a document with no id draws the whole file'),
    ('RS43', 'src/codec/svg/lower/lower_external.c', '  GVEC_Result r = gvec_lw_begin_in(n, doc, ctx->options, ctx->store, ctx->diagnostics, ctx, url, false);', '  GVEC_Result r = gvec_lw_begin_in(n, doc, ctx->options, ctx->store, ctx->diagnostics, ctx, NULL, false); (void)url;',
     'the references of an external document are resolved against the document that names it'),
    ('RS45', 'src/codec/svg/lower/lower_external.c', '  ctx->res->instantiations++;', '  ;',
     'instantiations are not counted'),
    ('RS46', 'src/codec/svg/lower/lower_external.c', '  ctx->marker_instances = nested->marker_instances;', '  ;',
     'the markers an external element drew are not counted in the lowering'),
    ('NF1', 'src/codec/svg/style/svg_sheet.c', '    return status == GMARK_CSS_OK && matches;', '    return status == GMARK_CSS_OK;',
     'a style element whose media does not match is applied all the same'),
    ('NF2', 'src/codec/svg/style/svg_sheet.c', '    if (!media_admits(context, e)) {', '    if (!media_admits(context, e) && false) {',
     'the media of a style element is not asked'),
    ('NF3', 'src/codec/svg/lower/lower_text.c', '  *mode = strcmp(v.keyword, "collapse") == 0 ? 0 : strcmp(v.keyword, "preserve-breaks") == 0 ? 3 : strcmp(v.keyword, "preserve") == 0 || strcmp(v.keyword, "break-spaces") == 0 ? 2 : 1;', '  *mode = 0;',
     'white-space never keeps the spaces'),
    ('NF4', 'src/codec/svg/lower/lower_stroke.c', '        scale = endless ? 0 : length / wanted;', '        scale = endless ? 0 : wanted / length;',
     'pathLength scales the dashes by its inverse'),
    ('AM1', 'src/codec/svg/lower/lower_text.c', '        g = gshgeom_path_append_arc(path, &moved);', '        g = gshgeom_path_append_arc(path, &arc);',
     'an arc is taken to the host space without the map'),
    ('NF5', 'src/codec/svg/lower/lower_stroke.c', '      style.dash_offset *= scale;', '      style.dash_offset *= 1;',
     'pathLength does not scale the dash offset'),
    ('NF6', 'src/codec/svg/lower/lower_text.c', '            dr->thickness = dec->thickness / 100.0 * ds->size;', '            dr->thickness = dec->thickness / 100.0;',
     'a percentage thickness of a decoration is not of the font size'),
    ('NF7', 'src/codec/svg/lower/lower_fonts.c', '  return rule->range_count == 0;', '  return true;',
     'the unicode-range of an @font-face rule is not looked at'),
    ('NF8', 'src/codec/svg/lower/lower_fonts.c', '    if (!best || d <= best_distance) {', '    if (!best || (d <= best_distance && d < 0)) {',
     'the first rule of a family is used, not the nearest in weight'),
    ('NF9', 'src/codec/svg/lower/lower_text.c', '    if (st->transform == 1) {', '    if (st->transform == 2) {',
     'text-transform: uppercase lowercases'),
    ('NF10', 'src/codec/svg/lower/lower_text.c', '      if (st->full_width) {', '      if (st->full_width && cp == 0) {',
     'text-transform: full-width is not applied'),
    ('NF13', 'src/codec/svg/style/svg_transform.c', '    if (!individual_ops(translate, rotate, scale, ops, &count)) {', '    if (false && !individual_ops(translate, rotate, scale, ops, &count)) {',
     'translate, rotate and scale are not applied'),
    ('VA1', TS, '      value = st->weight;', '      value = (double) axis.def / 65536.0;', 'font-weight does not move the wght axis'),
    ('VA2', TS, '      value = st->width;', '      value = (double) axis.def / 65536.0;', 'font-stretch does not move the wdth axis'),
    ('VA3', TS, '        value = -st->oblique;', '        value = st->oblique;', 'an oblique slants the wrong way'),
    ('VA4', TS, '      if (st->italic == 1) {\n        value = 1;', '      if (st->italic == 0) {\n        value = 1;', 'italic does not set the ital axis'),
    ('VA5', TS, '      if (!st->optical_none) {\n        value = st->size;', '      if (st->optical_none) {\n        value = st->size;', 'the optical size ignores font-optical-sizing'),
    ('VA6', TS, '        value = st->var_values[k];', '        (void) st->var_values[k];', 'font-variation-settings do not move an axis'),
    ('VA8', TS, '    while (j > 0 && ranks[j - 1] > rk) {', '    while (j > 0 && ranks[j - 1] > rk && false) {', 'the faces are not in the order of the families'),
    ('VA9', 'src/codec/svg/lower/lower_text.c', '      r = gvec_lw_scene_face(ctx, glyphs[g].face, glyphs[g].coord_count ? &variation : NULL,', '      r = gvec_lw_scene_face(ctx, glyphs[g].face, glyphs[g].coord_count && false ? &variation : NULL,', 'the glyphs are drawn at the default instance'),
    ('VA11', 'src/codec/svg/lower/lower_text.c', '\n    if (!close || close - tag != 4) {', '\n    if (!close || close - tag != 3) {', 'an axis tag is three letters'),
    ('TO1', TS, '  out->text_orientation = st->orientation == 1 ? GLAYINLINE_SPAN_ORIENT_UPRIGHT :', '  out->text_orientation = st->orientation == 1 ? GLAYINLINE_SPAN_ORIENT_SIDEWAYS :', 'text-orientation: upright lies the letters on their side'),
    ('TO3', 'src/codec/svg/lower/lower_text.c', '  st->orientation = gvec_lw_keyword_is(&v, "upright") ? 1 :', '  st->orientation = gvec_lw_keyword_is(&v, "upright") ? 0 :', 'text-orientation: upright is not read'),
    ('LG1', TS, '  out->language = st->language;', '  out->language = 0;', 'the lang does not reach the shaper'),
    ('LG2', 'src/codec/svg/lower/lower_text.c', 'guni_to_lower_at(source, count, i, (GUNI_CaseTailoring) st->tailoring,', 'guni_to_lower_at(source, count, i, GUNI_LANG_NONE,', 'a lowercase is not tailored by the language'),
    ('LG3', 'src/codec/svg/lower/lower_text.c', 'guni_to_upper_at(source, count, i, (GUNI_CaseTailoring) st->tailoring,', 'guni_to_upper_at(source, count, i, GUNI_LANG_NONE,', 'an uppercase is not tailored by the language'),
    ('LG4', 'src/codec/svg/lower/lower_text.c', 'find_attribute(e, "xml:lang");', 'find_attribute(e, "xml:lng");', 'xml:lang is not read'),
    ('LG5', 'src/codec/svg/lower/lower_text.c', '    if (a) {\n      const char * tag = gvec_svg_attribute_raw(a, n);', '    if (a && (gvec_svg_attribute_raw(a, n), *n)) {\n      const char * tag = gvec_svg_attribute_raw(a, n);', 'an empty lang does not end the search'),
    ('LG6', 'src/codec/svg/lower/lower_text.c', 'primary_language_is(tag, n, "az")', 'primary_language_is(tag, n, "aq")', 'Azerbaijani is not tailored'),
    ('LG7', 'src/codec/svg/lower/lower_text.c', 'primary_language_is(tag, n, "lt")', 'primary_language_is(tag, n, "lq")', 'Lithuanian is not tailored'),
    ('BG1', 'src/codec/svg/lower/lower_walk.c', '  if (r != GVEC_OK || decision != GVEC_LW_PAINT_DRAW) {\n    return r;\n  }\n  gvec_lw_geometry geometry;\n  const GSHSCENE_Resource * rect', '  if (r != GVEC_OK) {\n    return r;\n  }\n  gvec_lw_geometry geometry;\n  const GSHSCENE_Resource * rect', 'a transparent background is filled'),
    ('BG2', 'src/codec/svg/lower/lower_walk.c', '  r = gvec_lw_rect_path(ctx, 0, 0, width, height, &geometry, &rect);', '  r = gvec_lw_rect_path(ctx, 0, 0, width / 2, height, &geometry, &rect);', 'the background fills half the viewport'),
    ('BG3', 'src/codec/svg/lower/lower_walk.c', '  node->crisp = true;\n  node->content = true;\n  node->key = gvec_lw_key(root_element->key, ctx->chain, GVEC_LW_ROLE_BACKGROUND);', '  node->crisp = true;\n  node->content = false;\n  node->key = gvec_lw_key(root_element->key, ctx->chain, GVEC_LW_ROLE_BACKGROUND);', 'the background is not content'),
    ('BG4', 'src/codec/svg/lower/lower_walk.c', '  GVEC_Result background = lw_background(ctx, root, root_element);', '  GVEC_Result background = GVEC_OK; (void) lw_background;', 'the background is never drawn'),
    ('ML1', 'src/codec/svg/lower/lower_mask_layers.c', '  g->premultiplied = 1;', '  g->premultiplied = 0;', 'a CSS gradient is interpolated straight'),
    ('ML2', 'src/codec/svg/lower/lower_mask_layers.c', '  g->extend_start = g->extend_end = repeating ? GSHSCENE_EXTEND_REPEAT : GSHSCENE_EXTEND_PAD;', '  g->extend_start = g->extend_end = GSHSCENE_EXTEND_PAD;', 'a repeating gradient does not repeat'),
    ('ML3', 'src/codec/svg/lower/lower_mask_layers.c', 'l->named_mode == 1 ? GSHSCENE_MASK_ALPHA : l->named_mode == 2 ? GSHSCENE_MASK_LUMINANCE : 0', 'l->named_mode == 1 ? GSHSCENE_MASK_ALPHA : 0', 'a layer that names luminance does not override the mask-type of its element'),
    ('ML31', 'src/codec/svg/lower/lower_mask.c', 'if (mode.computed && strcmp(mode.computed, "match-source") != 0) {', 'if (0 && mode.computed && strcmp(mode.computed, "match-source") != 0) {', 'a mask element that a layer gives a mask-mode is read as the element alone'),
    ('ML4', 'src/codec/svg/lower/lower_mask_layers.c', 'l->composite == 1 ? GSHSCENE_COMPOSITE_SRC_OUT', 'l->composite == 1 ? GSHSCENE_COMPOSITE_SRC_IN', 'subtract is not source-out'),
    ('ML5', 'src/codec/svg/lower/lower_mask_layers.c', 'l->composite == 2 ? GSHSCENE_COMPOSITE_SRC_IN', 'l->composite == 2 ? GSHSCENE_COMPOSITE_SRC_OUT', 'intersect is not source-in'),
    ('ML6', 'src/codec/svg/lower/lower_mask_layers.c', 'l->composite == 3 ? GSHSCENE_COMPOSITE_XOR', 'l->composite == 3 ? GSHSCENE_COMPOSITE_SRC_OVER', 'exclude is not xor'),
    ('ML7', 'src/codec/svg/lower/lower_mask_layers.c', '  for (size_t i = count; i-- > 0;) {\n    const layer * l', '  for (size_t i = 0; i < count; i++) {\n    const layer * l', 'the layers are drawn top first'),
    ('ML8', 'src/codec/svg/lower/lower_mask_layers.c', '  if (which == 1 || which == 3) {', '  if (which == 1 && which == 3) {', 'the stroke-box has no stroke'),
    ('ML9', 'src/codec/svg/lower/lower_mask_layers.c', '        out->min.x -= half;', '        out->min.x += half;', 'the stroke-box shrinks'),
    ('ML10', 'src/codec/svg/lower/lower_mask_layers.c', '    out->max.x = vw;', '    out->max.x = vh;', 'the view-box is as wide as it is high'),
    ('ML11', 'src/codec/svg/lower/lower_mask_layers.c', 'double offset = position->kind == 2 ? (area_size - size) * position->v / 100.0', 'double offset = position->kind == 2 ? area_size * position->v / 100.0', 'a percentage position is of the area, not the free space'),
    ('ML12', 'src/codec/svg/lower/lower_mask_layers.c', '    double n = gmath_floor(area_size / size + 0.5);', '    double n = gmath_floor(area_size / size);', 'round rounds down'),
    ('ML13', 'src/codec/svg/lower/lower_mask_layers.c', '      step = size + (area_size - n * size) / (n - 1);', '      step = size;', 'space does not space'),
    ('ML14', 'src/codec/svg/lower/lower_mask_layers.c', '    const double s = l->size_keyword == 1 ? (sx < sy ? sx : sy) : (sx > sy ? sx : sy);', '    const double s = l->size_keyword == 1 ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);', 'contain and cover are exchanged'),
    ('ML15', 'src/codec/svg/lower/lower_mask_layers.c', '    tw = ratio ? th * iw / ih : aw;', '    tw = aw;', 'an auto width does not keep the ratio'),
    ('ML16', 'src/codec/svg/lower/lower_mask_layers.c', '    th = ratio ? tw * ih / iw : ah;', '    th = ah;', 'an auto height does not keep the ratio'),
    ('ML17', 'src/codec/svg/lower/lower_mask_layers.c', '        const double dx = sx * h, dy = sy * w; /* x to the right, y up */', '        const double dx = sx * w, dy = sy * h; /* x to the right, y up */', 'the corner gradient is not perpendicular to the diagonal'),
    ('ML18', 'src/codec/svg/lower/lower_mask_layers.c', '    out->position[out->count - 1] = 1;', '    out->position[out->count - 1] = 0;', 'the last stop has no position'),
    ('ML19', 'src/codec/svg/lower/lower_mask_layers.c', '        out->position[i] = high;', '        out->position[i] = out->position[i];', 'a stop can be before an earlier one'),
    ('ML20', 'src/codec/svg/lower/lower_mask_layers.c', '* (double) (k - i + 1) / (double) (j - i + 1);', '* (double) (k - i + 1) / (double) (j - i);', 'the stops without positions are not evenly spaced'),
    ('ML22', 'src/codec/svg/lower/lower_mask_layers.c', 'keyword == 0 ? near_side : keyword == 1 ? near_corner : keyword == 2 ? far_side : far_corner;', 'keyword == 0 ? far_side : keyword == 1 ? near_corner : keyword == 2 ? near_side : far_corner;', 'closest-side and farthest-side are exchanged'),
    ('ML23', 'src/codec/svg/lower/lower_mask_layers.c', 'const double k = keyword == 1 || keyword == 3 ? 1.4142135623730951 : 1.0;', 'const double k = 1.0;', 'an ellipse to a corner does not reach it'),
    ('ML24', 'src/codec/svg/lower/lower_mask_layers.c', '  if (border.n && !is(trim(border), "none")) {', '  if (false && border.n && !is(trim(border), "none")) {', 'a mask-border is drawn without'),
    ('ML25', 'src/codec/svg/lower/lower_mask_layers.c', '      if (!l->mode) {\n        /* A luminance layer', '      if (false && !l->mode) {\n        /* A luminance layer', 'a luminance layer is not made into alpha'),
    ('ML26', 'src/codec/svg/lower/lower_mask_layers.c', '        final_mode = l->mode ? GSHSCENE_MASK_ALPHA : GSHSCENE_MASK_LUMINANCE;', '        final_mode = GSHSCENE_MASK_ALPHA;', 'the mode of a single layer is not its own'),
    ('ML27', 'src/codec/svg/lower/lower_mask.c', '    *kind = 2;\n    return GVEC_OK;\n  }\n  for (size_t i = 0; i < v.reference_count; i++) {', '    *kind = 0;\n    return GVEC_OK;\n  }\n  for (size_t i = 0; i < v.reference_count; i++) {', 'a list of masks is not a layered mask'),
    ('ML28', 'src/codec/svg/lower/lower_mask.c', '    if (border.computed && strcmp(border.computed, "none") != 0) {', '    if (false && border.computed && strcmp(border.computed, "none") != 0) {', 'a mask-border is not noticed'),
    ('ML29', 'src/codec/svg/lower/lower_mask_layers.c', '  if (ax.count > TILES_MAX || ay.count > TILES_MAX || ax.count * ay.count > TILES_MAX) {', '  if (false) {', 'more tiles are drawn than the limit'),
    ('ML30', 'src/codec/svg/lower/lower_mask_layers.c', '  const size_t n = split(trim(images), false, image_list, LAYERS_MAX + 1);\n  if (n == 0 || n > LAYERS_MAX) {', '  const size_t n = split(trim(images), false, image_list, LAYERS_MAX + 1);\n  if (n == 0 || n > LAYERS_MAX + 100) {', 'more layers than the lowering keeps'),
]

PLANTS += [
    # The box of a `use` (design X6) and the list of filters (nested groups, the first innermost).
    ("X6a", CL, "gshgeom_map_translate(2, xy[0], xy[1], 0, &shift)", "gshgeom_map_translate(2, 0 * xy[0], 0 * xy[1], 0, &shift)", "the x and y of a use are left out of its box"),
    ("X6b", CL, "  if (gvec_lw_keyword_is(&display, \"none\") || gvec_svg_element_conditional_false(gvec_svg_instance_element(clone))) {", "  if (0) {", "a use of an element that display removes still has a box"),
    ("X6c", CL, "    return use_box(ctx, inst, &identity, box, known); /* in the use's own space: its `x` and `y` are inside it */", "    return GVEC_OK;", "a filter in the units of the box of a use has an empty box and is not rendered"),
    ("X6d", CL, "    if (use_leaf) {\n      bool ok;\n      r = use_box(ctx, ci, &inner, box, &ok);", "    if (use_leaf) {\n      bool ok;\n      r = use_box(ctx, ci, map, box, &ok);", "a use in a group is boxed without its own transform"),
    ("FL1", "src/codec/svg/lower/lower_filter.c", "    const size_t k = step_count - 1 - j;", "    const size_t k = j;", "a list of filters is applied last to first"),
    ("FL2", W, "      filter.groups[0]->opacity = opacity.number < 0 ? 0 : (opacity.number > 1 ? 1 : opacity.number);", "      filter.groups[filter.count - 1]->opacity = opacity.number < 0 ? 0 : (opacity.number > 1 ? 1 : opacity.number);", "the opacity of a filtered element with a list is applied inside the first filter, not to the result of the last"),
    ("FL3", "src/codec/svg/lower/lower_filter.c", "    if (!v.references[i].is_url && step_count && !steps[step_count - 1].is_url) {", "    if (0) {", "each filter function of a list is a filter group of its own"),
    # An image that is an SVG document (design R3).
    ("R3a", "src/codec/svg/lower/lower_image.c", "      w = box.width;\n      h = box.height;", "      w = 1;\n      h = 1;", "a document that gives no size is one pixel, not the viewBox's size"),
    ("R3g", "src/codec/svg/lower/lower_image.c", "    load.parameter_count = as->parameter_count;", "    load.parameter_count = 0;", "an SVG image is not given its link parameters"),
    ("R3h", "src/codec/svg/lower/lower_image.c", "= passed_count ? NULL : cache_find(ctx, e, as_stored);", "= cache_find(ctx, e, as_stored);", "a clone of an image takes the image another clone was given"),
    ("R3i", "src/codec/svg/lower/lower_image.c", "  r = gvec_lw_image_load(ctx, e, inst, state, &out->image);", "  const GVEC_Svg_Instance * original;\n  r = gvec_lw_instance_of(ctx, e, &original);\n  if (r == GVEC_OK) {\n    r = gvec_lw_image_load(ctx, e, original, state, &out->image);\n  }", "a clone of an image passes what its original stands for"),
    ("R3i", "src/codec/svg/lower/lower_external.c", "gvec_lw_link_parameters(ctx, inst, fragment", "gvec_lw_link_parameters(ctx, NULL, fragment", "a use of another document is drawn without its link parameters"),
    ("R3i", "src/codec/svg/lower/lower_mask_layers.c", "    GVEC_Result r = load_source(ctx, e, masked, l->image,", "    GVEC_Result r = load_source(ctx, e, NULL, l->image,", "the image of a mask is not passed the link parameters of the element"),
    ("R3b", "src/codec/svg/lower/lower_image.c", "  if (ctx->image_nesting >= GVEC_LW_IMAGE_NESTING_MAX) {", "  if (0) {", "SVG images nest without a bound"),
    ("R3c", W, "  nested->image_nesting = ctx->image_nesting + 1;", "  nested->image_nesting = 0;", "a document that names itself nests without a bound"),
    ("R3e", "src/codec/svg/lower/lower_filter.c", "  if (image.svg) {\n    return document_primitive(b, el, p, &image, &placed);\n  }\n  if (!gvec_lw_compose", "  if (0) {\n    return document_primitive(b, el, p, &image, &placed);\n  }\n  if (!gvec_lw_compose", "an feImage of an SVG document is drawn as an image of no raster"),
    ("R3f", W, "  clip->resource = rect;\n  clip->rule = GSHGEOM_FILL_NONZERO;\n  gshgeom_map_identity(2, &clip->map);", "  clip->resource = rect;\n  clip->rule = GSHGEOM_FILL_NONZERO;\n  gshgeom_map_identity(2, &clip->map);\n  clip->map.m[0][0] = 2;", "the clip of an SVG image's own box is the wrong size"),
    ("FL4", "src/codec/svg/lower/lower_filter.c", "    g->key = gvec_lw_key(e->key, hash2(ctx->chain, j == 0 ? 0 : 16u + (uint64_t) j), GVEC_LW_ROLE_FILTER);", "    g->key = gvec_lw_key(e->key, hash2(ctx->chain, 0), GVEC_LW_ROLE_FILTER);", "the groups of a list of filters share one key"),
    # feImage of an element (FL25).
    ("FE1", "src/codec/svg/lower/lower_filter.c", "gshgeom_map_translate(2, x0, y0, 0, &shift) != GSHGEOM_OK || !gvec_lw_compose(&b->local, &shift, &placed)", "gshgeom_map_translate(2, 0 * x0, y0, 0, &shift) != GSHGEOM_OK || !gvec_lw_compose(&b->local, &shift, &placed)", "the subregion's x does not place the element"),
    ("FE2", "src/codec/svg/lower/lower_filter.c", "    if (ctx->filter_active[i] == filter) {", "    if (0) {", "a filter met again through its own feImage is not a cycle"),
    ("FE3", "src/codec/svg/lower/lower_filter.c", "  p->slot = (uint32_t) b->slot_count;", "  p->slot = 0;", "every feImage of an element draws the first slot"),
    ("FE4", "src/codec/svg/lower/lower_filter.c", "    g = gshscene_list_instance(list, b->slot_pictures[i], &b->slot_maps[i], 0, 0.0);", "    g = gshscene_list_instance(list, b->slot_pictures[i], &b->slot_maps[0], 0, 0.0);", "every slot is placed as the first"),
    ("FE5", "src/codec/svg/lower/lower_filter.c", "  if (cycled || !holder->first) {", "  if (cycled) {", "an element that draws nothing is a slot of an empty picture"),
    ("FE6", "src/codec/svg/lower/lower_filter.c", " y0 = (p->subregion_mask & 2u) ? sub[1] : b->region[1];\n  if (x0 - x0 != 0 || y0 - y0 != 0) {\n    transparent_result(p); /* an edge that is not finite */", " y0 = (p->subregion_mask & 2u) ? sub[1] : 0;\n  if (x0 - x0 != 0 || y0 - y0 != 0) {\n    transparent_result(p); /* an edge that is not finite */", "the filter region's y is not the default"),
    # context paint outside a context, held magnitudes, currentColor in a filter.
    ("CX1", "src/codec/svg/lower/lower_marker.c", '      memset(&out->paint, 0, sizeof out->paint);\n      out->paint.kind = GVEC_SVG_PAINT_NONE;', '      out->paint = v.paint;', "a context paint outside a context is passed on unresolved"),
    ("HV1", "src/codec/svg/lower/lower_filter.c", "  if (*x > max) {\n    *x = max;", "  if (*x > max + 1.0e300) {\n    *x = max;", "a coefficient past the bound is not held to it"),
    ("HV2", "src/codec/svg/lower/lower_filter.c", "    hold_all(list_region + 2, 2, &held); /* the size is a length too", "    (void) held; /* the size is a length too", "a region's size past the bound is not held"),
    ("CC1", "src/codec/svg/lower/lower_filter.c", "    out->rgba[3] = 1;\n  }\n  out->rgba[3] *= c->color.rgba[3];", "    out->rgba[3] = 0;\n  }\n  out->rgba[3] *= c->color.rgba[3];", "currentColor in a flood is transparent when the lowering sets no foreground"),
    # an SVG image that is the image of itself (design R3).
    ("RC1", "src/codec/svg/lower/lower_image.c", "    if (up->source_hash == source_hash) {", "    if (up->source_hash == source_hash + 1) {", "a document that is the image of itself nests to the limit"),
    ("RC2", "src/codec/svg/lower/lower_walk.c", "  nested->source_hash = image->source_hash;", "  nested->source_hash = 0;", "the context of an image does not know which document it is"),
    # text positions are indexed by Unicode code point (SVG 2, addressable character).
    ("TU1", "src/codec/svg/lower/lower_text.c", "for (size_t at = l->start; at < l->end && at < t->count && at - l->start < l->count; at++) {", "for (size_t at = l->start; at < l->end && at < t->count && at - l->start < l->count; at += t->chars[at].cp > 0xFFFF ? 2u : 1u) {", "a character beyond plane 0 takes two position values"),
    # the font features of the cascade (read_features and what it applies)
    ("FV1", TX, "    if (strcmp(v.keyword, \"none\") == 0) {\n      fits = fits && set_feature(st, \"kern\", 0);", "    if (strcmp(v.keyword, \"none\") == 0) {\n      fits = fits && set_feature(st, \"kern\", 1);", "font-kerning none turns kerning on"),
    ("FV2", TX, "      st->features[i].value = value;\n      return true;", "      return true;", "a feature set again keeps its first value"),
    ("FV3", TX, "        if (!set_feature(st, ligatures[k], 0)) {", "        if (!set_feature(st, ligatures[k], 1)) {", "none turns the ligatures on"),
    ("FV4", TX, "{\"no-common-ligatures\", {\"liga\", \"clig\", NULL}, false}", "{\"no-common-ligatures\", {\"liga\", \"clig\", NULL}, true}", "no-common-ligatures asks for them"),
    ("FV5", TX, "{\"discretionary-ligatures\", {\"dlig\", NULL}, true}", "{\"discretionary-ligatures\", {\"hlig\", NULL}, true}", "discretionary ligatures are the historical ones"),
    ("FV7", TS, "      bool asked = false;\n      for (size_t k = 0; k < feature_count; k++) {\n        asked = asked || features[k].tag == offs[o];", "      bool asked = true;\n      for (size_t k = 0; k < feature_count; k++) {\n        asked = asked || features[k].tag == offs[o];", "letter-spacing keeps a ligature the text asks for off"),
    ("FV8", TX, "      else if (strncmp(p, \"off\", 3) == 0) {\n        value = 0;", "      else if (strncmp(p, \"off\", 3) == 0) {\n        value = 1;", "off is on"),
    ("FV9", TX, "      if (!close || close - tag != 4) {", "      if (!close || close - tag != 3) {", "a feature tag is three letters"),
    ("FV11", TX, "  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_FEATURE_SETTINGS, &v, &ok);", "  r = read_style(ctx, inst, GVEC_SVG_PROP_FONT_KERNING, &v, &ok);", "font-feature-settings is not read"),
    # the units of a length attribute (gvec_lw_unit_length): font-relative, the root's, the window's, and whose style an em is in
    ("UL1", W, "    *out = length->value * v.number;", "    *out = length->value * v.number * 0.5;", "an em is half a font size"),
    ("UL2", W, "    r = gvec_lw_instance_of(ctx, owner, &at);\n    if (r != GVEC_OK) {\n      return r;\n    }\n    r = gvec_svg_get(ctx->style, at, GVEC_SVG_PROP_FONT_SIZE, &v);", "    r = gvec_lw_instance_of(ctx, owner, &at);\n    if (r != GVEC_OK) {\n      return r;\n    }\n    r = gvec_svg_get(ctx->style, gvec_svg_instance_root(ctx->style), GVEC_SVG_PROP_FONT_SIZE, &v);", "an em is the root's font size, not the element's"),
    ("UL3", W, "    *out = length->value * side / 100.0;", "    *out = length->value * side / 10.0;", "a vw is a tenth of the viewport"),
    ("UL4", W, "GVEC_SVG_UNIT_VMIN ? (w < h ? w : h)", "GVEC_SVG_UNIT_VMIN ? (w < h ? h : w)", "a vmin is the larger side"),
    ("UL5", W, "length->unit == GVEC_SVG_UNIT_VH ? h :", "length->unit == GVEC_SVG_UNIT_VH ? w :", "a vh is of the width"),
    ("UL6", "src/codec/svg/style/svg_fonthooks.c", "const bool root = unit == GVEC_SVG_UNIT_REM || unit == GVEC_SVG_UNIT_REX", "const bool root = unit == GVEC_SVG_UNIT_REX", "a rem is the element's font size"),
    ("UL7", "src/codec/svg/lower/lower_gradient.c", "  return e ? e : start;\n}", "  return e ? start : start;\n}", "a gradient's length is in the em of the gradient that was asked, not the one that has the attribute"),
    ("UL8", "src/codec/svg/lower/lower_pattern.c", "    if (attribute && gvec_svg_attribute_class(attribute) != GVEC_SVG_ATTR_RAW) {\n      return e;\n    }\n  }\n  return start;", "    if (attribute && gvec_svg_attribute_class(attribute) != GVEC_SVG_ATTR_RAW) {\n      return start;\n    }\n  }\n  return start;", "a pattern's length is in the em of the pattern that was asked"),
    ("UL9", "src/codec/svg/lower/lower_mask.c", "  *error = gvec_lw_unit_length(ctx, mask, &length, out, &usable);", "  *error = gvec_lw_unit_length(ctx, ctx->document->root, &length, out, &usable);", "a mask's length is in the em of the root"),
    ("UL10", "src/codec/svg/lower/lower_text.c", "          GVEC_Result ur = gvec_lw_unit_length(ctx, child, &sl, &tp->offset, &usable);", "          GVEC_Result ur = gvec_lw_unit_length(ctx, ctx->document->root, &sl, &tp->offset, &usable);", "a startOffset is in the em of the root"),
    # a transform whose origin and percentages are of a bounding box (gvec_lw_box_transform and its sites)
    ("TB1", "src/codec/svg/style/svg_transform.c", "if ((percent || count > 0 || out->has_motion) && out->box != GVEC_SVG_BOX_VIEW) {", "if ((percent || out->has_motion) && out->box != GVEC_SVG_BOX_VIEW) {", "a transform in a fill box with an origin of 0% is not of the box"),
    ("TB2", CL, "transform->box == GVEC_SVG_BOX_STROKE || transform->box == GVEC_SVG_BOX_BORDER;", "transform->box == GVEC_SVG_BOX_STROKE;", "the border box is not the stroke box"),
    ("TB3", CL, "const bool stroke = transform->box == GVEC_SVG_BOX_STROKE || transform->box == GVEC_SVG_BOX_BORDER;", "const bool stroke = false;", "the stroke box is the fill box"),
    ("TB4", CL, "const double x = box.empty ? 0 : box.min.x, y = box.empty ? 0 : box.min.y;", "const double x = box.empty ? 0 : box.min.x, y = box.empty ? 0 : box.min.x;", "the box's top is its left"),
    ("TB5", CL, "const double w = box.empty ? 0 : box.max.x - box.min.x, h = box.empty ? 0 : box.max.y - box.min.y;", "const double w = box.empty ? 0 : box.max.x - box.min.x, h = box.empty ? 0 : box.max.x - box.min.x;", "the box's height is its width"),
    ("TB7", CL, "  ctx->box_stroke = saved;\n  ctx->box_of_transform", "  ctx->box_stroke = !saved;\n  ctx->box_of_transform", "the stroke flag of an enclosing box is not restored"),
    ("TB8", W, "else if (!gvec_lw_compose(frame, &own_map, &c->local)) {", "else if (!gvec_lw_compose(frame, &v.transform.map, &c->local)) {", "an element's transform ignores its box"),
    ("TB9", "src/codec/svg/lower/lower_mask.c", "  if (!gvec_lw_compose(frame, &own_map, &local)) {", "  if (!gvec_lw_compose(frame, &v.transform.map, &local)) {", "a masked element's transform ignores its box"),
    ("TB10", "src/codec/svg/lower/lower_filter.c", "  if (!gvec_lw_compose(frame, &own_map, &local)) {", "  if (!gvec_lw_compose(frame, &v.transform.map, &local)) {", "a filtered element's transform ignores its box"),
    ("TB12", "src/codec/svg/lower/lower_text.c", "          r = gvec_lw_box_transform(ctx, target_inst, &tv.transform, &path_map, &known);", "          known = true; r = GVEC_OK;", "a path's transform in a box is not made"),
    # colour bitmap glyphs (CBDT): the picture of a glyph a strike carries, the blank glyph of a face of pictures only, the placement, the budget.
    ("CB1", TX, "  if (fr != GFNT_OK) {\n    return GVEC_OK; /* the strike does not carry this glyph", "  if (0) {\n    return GVEC_OK; /* the strike does not carry this glyph", "a glyph the strike lacks is taken for a picture of nothing"),
    ("CB2", TX, "      if (!is_colour && glyphs[g].face && !gfnt_face_has_outlines(glyphs[g].face)) {", "      if (0 && !is_colour && glyphs[g].face && !gfnt_face_has_outlines(glyphs[g].face)) {", "a glyph of a face of pictures that its strike lacks is not blank"),
    ("CB3", TX, "      if (!is_colour && glyphs[g].face && !gfnt_face_has_outlines(glyphs[g].face)) {", "      if (glyphs[g].face && !gfnt_face_has_outlines(glyphs[g].face)) {", "a colour glyph of a face of pictures is skipped as blank"),
    ("CB4", TX, "  ctx->image_decoded += bytes;\n  const double sx", "  const double sx", "a colour glyph's picture does not count against the decoded bytes"),
    ("CB5", TX, "ctx->image_decoded + bytes > (uint64_t) limits->max_image_decoded_bytes) {\n    result = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, \"the colour glyphs", "ctx->image_decoded + bytes >= (uint64_t) limits->max_image_decoded_bytes) {\n    result = gvec_lw_refuse(ctx, e, GVEC_LOWER_LIMIT, \"the colour glyphs", "a picture of exactly the budget is refused"),
    ("CB6", TX, "const double sx = size / (double) strike.ppem_x, sy = size / (double) strike.ppem_y;", "const double sx = size / (double) strike.ppem_y, sy = size / (double) strike.ppem_x;", "the strike's ppem of each axis scales the other"),
    ("CB7", TX, "const double t[2] = {x + (double) bitmap.bearing_x * sx, y - (double) bitmap.bearing_y * sy};", "const double t[2] = {x + (double) bitmap.bearing_x * sx, y + (double) bitmap.bearing_y * sy};", "a picture hangs below the baseline by its bearing"),
    ("CB8", TX, "const double t[2] = {x + (double) bitmap.bearing_x * sx, y - (double) bitmap.bearing_y * sy};", "const double t[2] = {x, y - (double) bitmap.bearing_y * sy};", "a picture's left bearing is dropped"),
    ("CB9", TX, "  uint32_t ppem = size >= 1 ? (uint32_t) (size + 0.5) : 1;", "  uint32_t ppem = size >= 1 ? (uint32_t) size : 1;", "the size is truncated, not rounded, to the strike's ppem"),
    ("CB10", TX, "  const uint64_t bytes = (uint64_t) bitmap.width * (uint64_t) bitmap.height * 4u;", "  const uint64_t bytes = (uint64_t) bitmap.width * (uint64_t) bitmap.height * 3u;", "a picture's decoded size is counted at three bytes a pixel"),
    # The effects of a box of CSS layout (lower_effect.c): a box stands in for the element, and the element's own code makes the resource.
    ("EF1", CL, "    *all = !(box->max.x > box->min.x) || !(box->max.y > box->min.y);\n    return GVEC_OK;", "    *all = false;\n    return GVEC_OK;",
     "a clip in the units of the box, on a box with no area, is placed on it instead of hiding the box"),
    ("EF2", CL, "  if (gvec_lw_subject_box(ctx, inst, box)) {\n    return GVEC_OK;\n  }", "  if (false) {\n    return GVEC_OK;\n  }",
     "a filter or a mask in the units of the box does not find the box the caller measured"),
    ("EF3", "src/codec/svg/lower/lower_filter.c", "  return make_filter(ctx, subject, *own_space ? &identity : local, filter, state, out);", "  return make_filter(ctx, subject, local, filter, state, out);",
     "a filter of a box whose map rotates is made in the space of the list, where no sink filters it, and not in the box's own"),
    ("EF4", "src/codec/svg/lower/lower_effect.c", "    memset(ctx->refused, 0, count * sizeof *ctx->refused);", "    (void) count;",
     "a refusal is reported for the first box that meets it and for no other"),
    ("EF5", "src/codec/svg/lower/lower_effect.c", '  if (!available || gvec_svg_element_kind(target) != wanted[q->kind]) {', '  if (!available || (wanted[0] && gvec_svg_element_kind(target) != wanted[q->kind])) {',
     "a reference to an element of another kind is lowered as if it were the kind asked for"),
    ("EF6", "src/codec/svg/lower/lower_effect.c", "        out->clips[i].map = nodes[i]->map;", "        out->clips[i].map = q->map;",
     "a clip of a box is placed by the box's map alone, without the clipPath's units, transform and the shape's"),
    ("FO1", "src/codec/svg/lower/lower_foreign.c", "  const bool clips = !(gvec_lw_keyword_is(&overflow, \"visible\") || gvec_lw_keyword_is(&overflow, \"auto\"));", "  const bool clips = false;",
     "a foreignObject is never clipped to its rectangle, whatever its overflow says"),
    ("FO2", "src/codec/svg/lower/lower_foreign.c", "  uint32_t clamped = (a.x != x ? GVEC_FOREIGN_CLAMP_X : 0u) |", "  uint32_t clamped = 0u * (a.x != x ? GVEC_FOREIGN_CLAMP_X : 0u) |",
     "a clamp of the rectangle is drawn but not reported"),
    ("FO3", "src/codec/svg/lower/lower_foreign.c", "  use->map = at;", "  use->map = *local;",
     "the picture is drawn at the origin of the element and not at the corner of its rectangle"),
    ("FO4", "src/codec/svg/lower/lower_foreign.c", "  if (!(w > 0) || !(h > 0)) {\n    return remember(ctx, &entry, out);", "  if (!(w > 0) && !(h > 0)) {\n    return remember(ctx, &entry, out);",
     "an element with one size of zero or below is asked for its content and drawn"),
    ("FO5", "src/codec/svg/lower/lower_walk.c", "  ctx->frame_map = *frame;\n  GVEC_Result r = lw_element_body", "  GVEC_Result r = lw_element_body",
     "a foreignObject measured by an ancestor's box is asked under another map than the one it is drawn with"),
    ("FO6", "src/codec/svg/lower/lower_emit_edit.c", "  return trim(edit, parents[0], positions[0]);", "  return GVEC_OK;",
     "the edit of a picture the caller made keeps the nodes a former picture left"),
]

# The root check of L8 is unreachable while the probe is correct (the probe
# refuses every document whose root it would refuse), so a plant that removes
# it alone cannot be caught by any test. It is planted together with the probe
# defect it guards against, and must then be caught.
PLANTS += [
    ('CG1', 'src/codec/svg/lower/lower_mask_layers.c', 'const double a0 = from_degrees - 90.0 + 360.0 * start;', 'const double a0 = from_degrees + 360.0 * start;', 'a conic gradient starts at +x, not at the top'),
    ('CG2', 'src/codec/svg/lower/lower_mask_layers.c', 'g->a1 = a0 + 360.0 * (end - start);', 'g->a1 = a0 + 360.0;', 'a repeating conic gradient repeats every turn'),
    ('CG3', 'src/codec/svg/lower/lower_mask_layers.c', 'g->extend_start = g->extend_end = GSHSCENE_EXTEND_REPEAT;\n  }\n  bool expanded;', 'g->extend_start = g->extend_end = GSHSCENE_EXTEND_PAD;\n  }\n  bool expanded;', 'a conic gradient does not wrap'),
    ('CG4', 'src/codec/svg/lower/lower_mask_layers.c', 'if (stops->position[0] > 0 && stops->count < STOPS_MAX) {', 'if (false && stops->position[0] > 0 && stops->count < STOPS_MAX) {', 'a conic gradient has no stop at the start of the turn'),
    ('CG5', 'src/codec/svg/lower/lower_mask_layers.c', 'm.exponent = (double) gmath_log(0.5) / (double) gmath_log(hn);', 'm.exponent = (double) gmath_log(hn) / (double) gmath_log(0.5);', 'a hint bends the other way'),
    ('CG6', 'src/codec/svg/lower/lower_mask_layers.c', 'const GSHSCENE_Gradient_Stop jump = hn <= 0.0 ? stops->stops[i + 1] : stops->stops[i];', 'const GSHSCENE_Gradient_Stop jump = hn <= 0.0 ? stops->stops[i] : stops->stops[i + 1];', 'a hint at the end of its stretch jumps the wrong way'),
    ('CG7', 'src/codec/svg/lower/lower_mask_layers.c', '#define SAMPLE_TOLERANCE (1.0 / 512.0)', '#define SAMPLE_TOLERANCE (1.0 / 2.0)', 'a sampled gradient is far from its curve'),
    ('CG8', 'src/codec/svg/lower/lower_mask_layers.c', 'm.method = method ? method : "in srgb";', 'm.method = method ? method : "in oklab";', 'a hint interpolates in oklab'),
    ('CG9', 'src/codec/svg/lower/lower_mask_layers.c', 'if (i + 3 < *count + 0 && is(tokens[i + 3], "hue")) {', 'if (false) {', 'a hue method is not read'),
    ('MP1', 'src/codec/svg/lower/lower_mask_layers.c', '*out = (amount) {3, a.v, sign * b.v};', '*out = (amount) {3, a.v, b.v};', 'an offset from the far edge is from the near edge'),
    ('MN1', 'src/codec/svg/lower/lower_mask.c', '  if (nested_kind == 2) {', '  if (false && nested_kind == 2) {', "the layers of a mask element's own mask are not applied"),
    ('TX5', 'src/codec/svg/lower/lower_text_flow.c', 'align = props.align_last >= 0 ? props.align_last : align == 5 ? 0 : align;', 'align = props.align_last >= 0 ? props.align_last : align;', 'the last line is justified'),
    ('TX9', 'src/codec/svg/lower/lower_text_flow.c', 'if (len == 7 && memcmp(text + start, "hanging", 7) == 0) {', 'if (len == 7 && memcmp(text + start, "hangina", 7) == 0) {', 'hanging is not read'),
    ('TX10', 'src/codec/svg/lower/lower_text_flow.c', '*out = number * size / 100.0;', '*out = number + 0 * size;', 'a percentage indent is in pixels'),
    ('IS1', 'src/codec/svg/lower/lower_mask_layers.c', '(resolution_of >= 1 ? (best < 1 || resolution_of < best) :', '(resolution_of >= 1 ? (best < 1 || resolution_of > best) :', 'an image-set takes the greatest resolution'),
    ('IS2','src/codec/svg/lower/lower_mask_layers.c','      iw /= l->resolution; /* the size in CSS pixels */','      iw /= 1; /* the size in CSS pixels */','an image-set image is not sized by its density'),
    ('SY1', 'src/codec/svg/lower/lower_text.c', 'const double degrees = st->italic == 2 ? st->oblique : 14.0;', 'const double degrees = st->italic == 2 ? st->oblique : 20.0;', 'a synthetic italic leans 20 degrees'),
    ('SY2', 'src/codec/svg/lower/lower_text.c', 'const double lean[4] = {1, -slant, 0, 1}, shift[2] = {slant * glyphs[g].y, 0};', 'const double lean[4] = {1, -slant, 0, 1}, shift[2] = {0, 0};', 'a leaned glyph is leaned about the origin, not its baseline'),
    ('SY3', 'src/codec/svg/lower/lower_text.c', 'if (!face || st->italic == 0 || !st->synthesis_style) {', 'if (!face || st->italic == 0) {', 'font-synthesis-style: none leans the text'),
    ('SY4', 'src/codec/svg/lower/lower_text.c', 'const double fraction = size <= 9 ? 1.0 / 24.0 : size >= 36 ? 1.0 / 32.0 :', 'const double fraction = size <= 9 ? 1.0 / 24.0 : size >= 36 ? 1.0 / 24.0 :', 'synthetic bold does not thin with the size'),
    ('SY5', 'src/codec/svg/lower/lower_text.c', 'os2->weight_class >= 600) {\n    return 0;\n  }\n  const double fraction', 'os2->weight_class >= 6000) {\n    return 0;\n  }\n  const double fraction', 'a bold face is emboldened again'),
    ('SY6', 'src/codec/svg/lower/lower_text.c', 'if (!face || !st->synthesis_weight || !(st->weight >= 600)) {', 'if (!face || !st->synthesis_weight || !(st->weight >= 100)) {', 'a regular weight is emboldened'),
    ('SY7', 'src/codec/svg/lower/lower_walk.c', '        if (bold_node) {\n          pair[parts++] = bold_node;', '        if (false && bold_node) {\n          pair[parts++] = bold_node;', 'synthetic bold is not drawn'),
    ('SH1', 'src/codec/svg/lower/lower_filter.c', 'gvec_svg_format_number(number[2], lengths[2] / 2.0, 9);', 'gvec_svg_format_number(number[2], lengths[2], 9);', 'a text shadow blurs by its whole radius'),
    ('SH2', 'src/codec/svg/lower/lower_filter.c', 'in->index = (uint32_t) shadow_results[shadows - 1 - k];', 'in->index = (uint32_t) shadow_results[k];', 'the first shadow is under the others'),
    ('SH3', 'src/codec/svg/lower/lower_filter.c', '    text->kind = GSHSCENE_FILTER_INPUT_SOURCE_GRAPHIC;\n    text->index = 0;', '    text->kind = GSHSCENE_FILTER_INPUT_SOURCE_ALPHA;\n    text->index = 0;', 'the text is not drawn over its shadow'),
    ('SH4', 'src/codec/svg/lower/lower_filter.c', '      q->mode = GSHSCENE_FILTER_COMPOSITE_IN;\n      q->color_space = GSHSCENE_FILTER_SPACE_SRGB;\n      b.inputs[at3][0].kind', '      q->mode = GSHSCENE_FILTER_COMPOSITE_OVER;\n      q->color_space = GSHSCENE_FILTER_SPACE_SRGB;\n      b.inputs[at3][0].kind', 'a text shadow is not cut to the glyphs'),
    ('SH5', 'src/codec/svg/lower/lower_filter.c', '    b.inputs[idx][0].kind = GSHSCENE_FILTER_INPUT_SOURCE_ALPHA;', '    b.inputs[idx][0].kind = GSHSCENE_FILTER_INPUT_SOURCE_GRAPHIC;', "a text shadow is of the glyphs' colors, not their alpha"),
    ('SH6', 'src/codec/svg/lower/lower_walk.c', 'if (shadow_value.computed && strcmp(shadow_value.computed, "none") != 0) {', 'if (false && shadow_value.computed && strcmp(shadow_value.computed, "none") != 0) {', 'text-shadow is ignored'),
    ('PD1', 'src/codec/svg/lower/lower_path.c', '  if (n > 6 && memcmp(text, "path(", 5) == 0 && text[n - 1] == \')\') {', '  if (false && n > 6 && memcmp(text, "path(", 5) == 0 && text[n - 1] == \')\') {', 'the path() form of the d property is not read'),
    ('MN2', 'src/codec/svg/lower/lower_mask_layers.c', 'gvec_svg_element_kind(target) != GVEC_SVG_KIND_MASK || gvec_lw_mask_is_open(ctx, target)) {', 'gvec_svg_element_kind(target) != GVEC_SVG_KIND_MASK) {', 'a mask that names itself in a layer is followed without end'),
    ('MN3', 'src/codec/svg/lower/lower_mask.c', '    ctx->mask_stack[ctx->mask_depth++] = mask;\n    r = gvec_lw_mask_layers(ctx, mask_inst, local, &inner, &nested);', '    r = gvec_lw_mask_layers(ctx, mask_inst, local, &inner, &nested);', 'the mask is not open while its own layers are made'),
    ('BD9', 'src/codec/svg/lower/lower_mask_layers.c', '  const double count = gmath_ceil(length / tile);\n  if (count > (double) capacity) {\n    return capacity + 1;\n  }', '  const double count = gmath_ceil(length / tile);\n  if (false) {\n    return capacity + 1;\n  }', 'a border edge repeated more than the lowering keeps is cut off silently'),
    ('FD1','src/codec/svg/lower/lower_filter.c','      p->scale_y = along[1];','      p->scale_y = along[0];','the displacement along y is the one along x'),
    ('FD2','src/codec/svg/lower/lower_filter.c','      lengths_to_list(b, along);\n      p->scale_y','      p->scale_y','the displacement scale is not put through the map'),
]

PAIRED = [
    ("L8", [("src/codec/svg/svg_load.c", '  if (!root || !gmark_tree_element_is(root, GMARK_TREE_NS_SVG, "svg")) {',
             "  if (!root) {"),
            ("src/codec/svg/svg_codec.c",
             "if (event.namespace_uri && strcmp(event.namespace_uri, GMARK_TREE_NS_SVG) == 0 && event.local_name &&",
             "if (event.local_name &&")],
     "the root check removed, behind a probe that accepts any svg"),
    # The inflation cap is enforced twice, where the buffer grows and on the
    # final size, each covering the other; loosening one alone is caught by
    # neither test. Loosened together (by 4 KiB), the cap must be seen to fail.
    ("L6", [("src/codec/transport.c", "  if (out->capacity > out->max) {", "  if (out->capacity > out->max + 4096) {"),
            ("src/codec/transport.c", "  if (grown > out->max + 1) {\n    grown = out->max + 1;",
             "  if (grown > out->max + 4096) {\n    grown = out->max + 4096;"),
            ("src/codec/transport.c", "  if (r == GVEC_OK && out->size > out->max) {", "  if (r == GVEC_OK && out->size > out->max + 4096) {")],
     "the inflation cap is 4 KiB too loose"),
]

PLANTS += [
    # Wrapped text: the lines of an inline-size and of the shapes a text flows into (SVG 2, 11.7).
    # Wrapped text: the paragraph layout breaks the lines and fills the shapes, and has plants of its own for how it does; these are what this library does of it (design.md S17).
    ('WR4', FL, '      shift_along += band_left + anchor * (band_width - line->extent) - line->offset;', '      shift_along += band_left + anchor * 0 * (band_width - line->extent) - line->offset;', 'text-anchor does not put a wrapped line in its stretch'),
    ('WR4', FL, '      if (line_rtl && anchor != 0.5) {\n        anchor = 1.0 - anchor;\n      }', '      if (false && line_rtl && anchor != 0.5) {\n        anchor = 1.0 - anchor;\n      }', 'start and end are not the other way round in a right-to-left line'),
    ('WR5', TS, '  if (newline) {\n    return 0x0A; /* a line feed the white space keeps', '  if (false && newline) {\n    return 0x0A; /* a line feed the white space keeps', 'a line feed that the white space keeps does not end a line'),
    ('WR8', FL, '  o->text_wrap_style = gvec_lw_keyword_is(&v, "balance") ? GLAYINLINE_TEXT_WRAP_BALANCE : GLAYINLINE_TEXT_WRAP_AUTO;', '  o->text_wrap_style = GLAYINLINE_TEXT_WRAP_AUTO;', 'text-wrap: balance is not applied'),
    ('WR9', FL, '  o->word_break = gvec_lw_keyword_is(&v, "break-all") ? GLAYINLINE_WORD_BREAK_BREAK_ALL', '  o->word_break = gvec_lw_keyword_is(&v, "break-allx") ? GLAYINLINE_WORD_BREAK_BREAK_ALL', 'break-all breaks no word'),
    ('WR10', FL, '      : gvec_lw_keyword_is(&v, "keep-all")            ? GLAYINLINE_WORD_BREAK_KEEP_ALL', '      : gvec_lw_keyword_is(&v, "keep-allx")            ? GLAYINLINE_WORD_BREAK_KEEP_ALL', 'keep-all does not keep letters together'),
    ('WR11', FL, '  o->hyphens = gvec_lw_keyword_is(&v, "none") ? GLAYINLINE_HYPHENS_NONE : GLAYINLINE_HYPHENS_MANUAL;', '  o->hyphens = GLAYINLINE_HYPHENS_MANUAL;', 'hyphens: none breaks at a soft hyphen'),
    ('WR12', FL, '  o->no_wrap = gvec_lw_keyword_is(&v, "nowrap");', '  o->no_wrap = false;', 'nowrap text is wrapped'),
    ('WR13', FL, '  o->overflow_wrap = gvec_lw_keyword_is(&v, "anywhere") ? GLAYINLINE_OVERFLOW_WRAP_ANYWHERE', '  o->overflow_wrap = gvec_lw_keyword_is(&v, "anywherex") ? GLAYINLINE_OVERFLOW_WRAP_ANYWHERE', 'overflow-wrap: anywhere does not break a word'),
    ('WR14', TS, '    out->line_height.value = st->line_height > 0 ? st->line_height : 0;', '    out->line_height.value = 0;', 'a line height that is a length makes no line box of its own'),
    ('WR15', FL, '  const double rect_left = area ? 0 : x0 - rect_anchor * props.size;', "  (void) rect_anchor;\n  const double rect_left = area ? 0 : x0;", 'a right-to-left rectangle extends to the right of its x'),
    ('WR16', FL, '  return t->vertical_lr ? -across : layout->width - across;', '  return layout->width - across;', 'the columns of vertical-lr text go to the left'),
    ('WR18', FL, '  t->length_count = 0; /* textLength is not applied to wrapped text (SVG 2, 11.2.1) */', '  /* textLength is applied to wrapped text */', 'textLength is applied to wrapped text'),
    ('WR19', FL, '    c->has_x = c->has_y = c->has_dy = c->has_rotate = c->chunk_start = false;\n    c->x = c->y = c->dx = c->dy = c->rotate = 0;', '    c->chunk_start = false;', 'the positions of the characters of a wrapped text are kept'),
    ('WR21', TS, '      if (run->hanging) {\n        continue; /* a space that hangs off the line\'s end is not on the line */', '      if (false && run->hanging) {\n        continue; /* a space that hangs off the line\'s end is not on the line */', 'the spaces that hang off a line are drawn on it'),
    ('WR22', TS, '        if (!run->hyphen && ch == shy_char) {', '        if (false && !run->hyphen && ch == shy_char) {', 'a soft hyphen the line ends at is drawn as well as its hyphen'),
    ('WR23', TS, '  const bool zero_counts = wrap != NULL;', '  const bool zero_counts = false;', 'the space of a span of size 0 is no place to break a wrapped line'),
    ('WR24', FL, '  w->strut = true;', '  w->strut = false;', 'a line of a wrapped text has no strut of the text element'),
    ('WR25', TS, '      if (!st->emphasis || !(st->size > 0)) {', '      if (true) {', 'the marks of a wrapped text take no room in its lines'),
    ('WF1', FL, '    flow.policy = GLAYINLINE_FLOW_STOP; /* the text that does not fit in the shape is not drawn */', '    flow.policy = GLAYINLINE_FLOW_PROGRESS;', 'the text that does not fit the shape is drawn over its edge'),
    ('WF3', FL, '    flow.policy = GLAYINLINE_FLOW_STOP;', '    flow.top += 1;\n    flow.policy = GLAYINLINE_FLOW_STOP;', 'a line that begins at the shape\'s top edge is put a unit below it'),
    ('AR3', "src/codec/svg/lower/lower_text_area.c", '  out->even_odd = even_odd;', '  out->even_odd = even_odd && false;', 'an even-odd shape has no hole'),
    ('AR4', "src/codec/svg/lower/lower_text_area.c", '        fy = -x;\n      }', '        fy = x;\n      }', 'the columns of vertical text start at the left'),
    ('AR5', "src/codec/svg/lower/lower_text_area.c", '      if (t->vertical_lr) {\n        fy = -fy;\n      }', '      if (false) {\n        fy = -fy;\n      }', 'the shape of vertical-lr text is not mirrored'),
    ('AR9', "src/codec/svg/lower/lower_text_area.c", '  options.padding = area->padding;', '  options.padding = 0;', 'the padding does not inset the shape'),
    ('AR10', "src/codec/svg/lower/lower_text_area.c", '  options.margin = area->margin;', '  options.margin = 0;', 'the margin does not keep the text from a subtracted shape'),
    ('AR11', "src/codec/svg/lower/lower_text_area.c", '  options.subtract_count = area->subtract_count;', '  options.subtract_count = 0;', 'the shapes subtracted are not taken out'),
    ('WP1', 'src/codec/svg/lower/lower_text.c', "      newline = cp == '\\n' && preserve >= 2; /* a forced line break", "      newline = cp == '\\n' && preserve >= 3; /* a forced line break", 'preserved white space does not keep its line feeds'),
    ('WP2', 'src/codec/svg/lower/lower_text.c', '      if (preserve == 3) {\n        /* `preserve-breaks`', '      if (preserve == 4) {\n        /* `preserve-breaks`', 'preserve-breaks keeps the spaces'),
    ('WP3', 'src/codec/svg/lower/lower_text.c', '        st->line_height = number * st->size;', '        st->line_height = number;', 'a line-height number is a length'),
]

PLANTS += [
    # Animation at a time: SMIL timing and values, the cascade order, motion, discard, CSS Animations (design A1 to A12).
    ('AN1', 'src/codec/svg/animate/anim_time.c', '  if (out->frozen && rest == 0 && at > 0) {', '  if (false && out->frozen && rest == 0 && at > 0) {', 'a whole number of repeats freezes at the start of the next'),
    ('AN2', 'src/codec/svg/animate/anim_time.c', '    if (i < bl->n && bl->v[i].t > s->cur.b && bl->v[i].t < ae) {', '    if (false && i < bl->n && bl->v[i].t > s->cur.b && bl->v[i].t < ae) {', 'restart="always" does not restart an active interval'),
    ('AN3', 'src/codec/svg/animate/anim_time.c', '    if (m.heap_n == 0 || !(m.heap[0].t <= time)) {', '    if (m.heap_n == 0 || !(m.heap[0].t < time)) {', 'a boundary at the time sampled is not passed: an interval is still active at its end'),
    ('AN4', 'src/codec/svg/animate/anim_time.c', '  if (lo > hi) {\n    lo = 0;\n    hi = INFINITY;\n  }', '  if (false) {\n    lo = 0;\n    hi = INFINITY;\n  }', 'a min greater than the max is not ignored'),
    ('AN5', 'src/codec/svg/animate/anim_time.c', '      if (ae > 0 || (b == 0 && ae == 0)) {', '      if (true) {', 'an interval that ends before the document begins is used'),
    ('AN6', 'src/codec/svg/animate/anim_doc.c', '    return x->sample.begin < y->sample.begin ? -1 : 1;', '    return x->sample.begin < y->sample.begin ? 1 : -1;', 'the earlier begin is on top of the sandwich'),
    ('AN7', 'src/codec/svg/animate/anim_doc.c', '  return x->e->order < y->e->order ? -1 : x->e->order > y->e->order ? 1 : 0;', '  return x->e->order < y->e->order ? 1 : x->e->order > y->e->order ? -1 : 0;', 'the earlier in document order is on top of the sandwich'),
    ('AN8', 'src/codec/svg/animate/anim_doc.c', '  if (a->mode == MODE_TO) {\n    a->additive = false;\n    a->accumulate = false;\n  }', '  if (a->mode == MODE_TO) {\n    a->accumulate = false;\n  }', 'a to-animation is additive'),
    ('AN9', 'src/codec/svg/animate/anim_doc.c', '  if (a->mode == MODE_BY) {\n    a->additive = true;\n  }', '  if (a->mode == MODE_BY) {\n    a->additive = false;\n  }', 'a by-animation replaces the value beneath'),
    ('AN10', 'src/codec/svg/animate/anim_doc.c', '        f[k++] = (gvec_anim_frame){i + 1 < n ? key_time(a, i + 1, n) : 1, text, a->vals[i].n, -1};', '        f[k++] = (gvec_anim_frame){key_time(a, i, n), text, a->vals[i].n, -1};', 'a discrete value is held for no time'),
    ('AN11', 'src/codec/svg/animate/anim_doc.c', '    if (!has_distance || !paced_times(c, a, dist, keyed)) {', '    if (true) {', 'paced is linear'),
    ('AN12', 'src/codec/svg/animate/anim_doc.c', '    l = spline(a->splines + 4 * i, l);', '    l = l;', 'keySplines are not applied'),
    ('AN13', 'src/codec/svg/style/svg_transform.c', 'gshgeom_map_compose(&motion, &result, &result) != GSHGEOM_OK', 'gshgeom_map_compose(&result, &motion, &result) != GSHGEOM_OK', 'the motion is inside the transform'),
    ('AN14', 'src/codec/svg/animate/anim_doc.c', 'a->rotate == ROT_AUTO_REVERSE ? angle + 180 : a->rotate_angle;', 'a->rotate == ROT_AUTO_REVERSE ? angle : a->rotate_angle;', 'auto-reverse is auto'),
    ('AN15', 'src/codec/svg/animate/anim_doc.c', '  if (a->calc == CALC_PACED) {\n    distance = p * path->length;', '  if (true) {\n    distance = p * path->length;', 'a linear motion along a path moves by distance'),
    ('AN16', 'src/codec/svg/animate/anim_doc.c', '          discarded[a->target->order] = 1;', '          discarded[a->target->order] = 0;', 'discard removes nothing'),
    ('AN17', 'src/codec/svg/style/svg_anim_style.c', '  out->css_class = 1;', '  out->css_class = 0;', 'a SMIL value is above the CSS Animations'),
    ('AN18', 'src/codec/svg/style/svg_anim_style.c', '  *time_ms = effect->paused ? 0 : context->animation_time_ms;', '  *time_ms = context->animation_time_ms;', 'a paused CSS animation runs'),
    ('AN19', 'src/codec/svg/lower/lower_walk.c', '  const bool animated = animate && (timed || ctx->document->has_time);', '  const bool animated = animate && options;', 'a static lowering applies animation'),
    ('AN20', 'src/codec/svg/lower/lower_external.c', 'ctx, url, false);', 'ctx, url, true);', 'a use of another document is animated'),
    ('AN21', 'src/codec/svg/style/svg_anim_style.c', "      out[k++] = 'p';\n      out[k++] = 'x';", '', 'a length with no unit is not a length'),
    ('AN22', 'src/codec/svg/animate/anim_value.c', '  if (c->bounding_box) {\n    return u == GVEC_SVG_UNIT_PERCENT ? x / 100 : x;\n  }', '  if (false) {\n    return u == GVEC_SVG_UNIT_PERCENT ? x / 100 : x;\n  }', 'a percentage in object bounding box units is of the viewport'),
    ('AN23', 'src/codec/svg/animate/anim_value.c', '          x = x != 0 ? 1 : 0;', '          x = x;', 'a flag of path data is interpolated as a fraction and written as one'),
    ('AN24', 'src/codec/svg/animate/anim_time.c', '  } else if (m == 3 && memcmp(metric, "min", 3) == 0) {\n    scale = 60;', '  } else if (m == 3 && memcmp(metric, "min", 3) == 0) {\n    scale = 1;', 'a minute is a second'),
    ('AN25', 'src/codec/svg/animate/anim_doc.c', '  spec->sync = is(name, "begin") ? GVEC_ANIM_SYNC_BEGIN : GVEC_ANIM_SYNC_END;', '  spec->sync = GVEC_ANIM_SYNC_BEGIN;', 'id.end is id.begin'),
    ('AN26', 'src/codec/svg/animate/anim_doc.c', '          gvec_anim_value_add(&out, &last, smp->iteration);', '          (void) last;', 'an attribute does not accumulate'),
    ('AN27', 'src/codec/svg/lower/lower_gradient.c', ' && !gvec_anim_animates(ctx->document, e, "gradientTransform")) {', ') {', 'an animated gradientTransform that is not written is not read'),
    ('AN28', 'src/codec/svg/animate/anim_doc.c', '  if (a->kt[0] != 0) {\n    return false;\n  }', '  if (false) {\n    return false;\n  }', 'keyTimes that do not begin at 0 are accepted'),
    ('AN29', 'src/codec/svg/animate/anim_doc.c', '    gvec_anim_buf_put(&b, "path(\\"", 6);', '    gvec_anim_buf_put(&b, "", 0);', 'an animated d is not a path() value'),
    ('AN30', 'src/codec/svg/animate/anim_time.c', '    if (v == begin && v == skip_equal) {', '    if (false && v == begin && v == skip_equal) {', 'an end used by a zero-length interval ends the next one too'),
    ('AN31', 'src/codec/svg/animate/anim_doc.c', '      double d = clock_or(v, INFINITY, &ok);\n      if (ok && d > 0) {\n        t->dur = d;', '      double d = clock_or(v, INFINITY, &ok);\n      if (ok && d >= 0) {\n        t->dur = d;', 'a dur of 0 is a duration'),
    # text-underline-position (design.md, "Text: the CSS text properties")
    ('UP1', 'src/codec/svg/lower/lower_text.c', '            if (kind == 1 && side == 2) {', '            if (kind == 1 && side == 1) {', 'right puts the underline on the left and left on the right'),
    ('UP2', 'src/codec/svg/lower/lower_text.c', '              under_edge = glyphs[g].cell_y1 > under_edge ? glyphs[g].cell_y1 : under_edge;', '              under_edge = under_edge + 0 * glyphs[g].cell_y1;', 'under is the first glyph\'s text-under edge, not the lowest'),
    ('UP3', 'src/codec/svg/lower/lower_text.c', '          const bool typographic_vertical = t.vertical && ds->orientation != 2;', '          const bool typographic_vertical = t.vertical;', 'sideways text is taken for a vertical typographic mode'),
    ('UP4', 'src/codec/svg/lower/lower_text.c', '(kind == 2 && side == 2)) {', '(kind == 2 && side == 3)) {', 'an overline stays on the right under an underline that went right'),
    ('UP5', 'src/codec/svg/lower/lower_text.c', 'base - (double) post->underline_position * sc : base) + offset + dr->thickness / 2;', 'base - (double) post->underline_position * sc : base) + offset;', 'from-font centers the line on the metric instead of putting its top there'),
    # capitals and positions through font's shaper (design.md H30d)
    ('FV1', TS, '  out->caps = st->caps;', '  out->caps = GFNT_CAPS_NORMAL;', 'font-variant-caps does not reach the shaper'),
    ('FV2', 'src/codec/svg/lower/lower_text.c', '    st->forbid_synthesis |= GFNT_SYNTHESIS_NO_SMALL_CAPS;', '    st->forbid_synthesis |= 0;', 'font-synthesis-small-caps: none forbids nothing'),
    ('FV3', TS, '          out->size *= run->position_scale;', '          out->size *= 1.0;', 'a synthetic superscript is drawn at the full size'),
    ('FV4', TS, '          out->size *= run->small_caps_scale;', '          out->size *= 1.0;', 'a synthetic small capital is drawn at the full size'),
    ('FV6', 'src/codec/svg/lower/lower_text.c', '    st->forbid_synthesis |= GFNT_SYNTHESIS_NO_POSITION;', '    st->forbid_synthesis |= 0;', 'font-synthesis-position: none forbids nothing'),
    # emphasis marks (design.md H30e)
    ('EM1', 'src/codec/svg/lower/lower_text.c', '        oy = st->emphasis_under ? y1 + ascent : y0 - descent;', '        oy = y0 - descent;', 'text-emphasis-position: under draws the marks over'),
    ('EM2', 'src/codec/svg/lower/lower_text.c', ': glayinline_emphasis_marks_unit(cps + c, c_end - c);', ': c_end > c;', 'punctuation and spaces take marks'),
    ('EM3', 'src/codec/svg/lower/lower_text.c', '      piece->has_color = glyphs[g].mark != 0;', '      piece->has_color = false;', 'a mark is painted with the fill, not text-emphasis-color'),
    ('EM4', 'src/codec/svg/lower/lower_text.c', '        oy = st->emphasis_left ? y1 + advance : y0;', '        oy = y0;', 'left puts vertical marks on the right'),
    ('EM5', 'src/codec/svg/lower/lower_text.c', '      const double cx = x0 + (x1 - x0) * ((double) u + 0.5) / (double) units;', '      const double cx = x0 + (x1 - x0) * ((double) u + 0.0) / (double) units;', 'a mark is put at the start of its character, not its middle'),
    ('EM6', 'src/codec/svg/lower/lower_text.c', '          mk->x = ox + pen + dx;', '          mk->x = ox + pen + dx;\n          mk->rotate = 0;', 'a mark does not turn with its character'),
    ('EM7', 'src/codec/svg/lower/lower_text.c', '    const double m = st->size / 2;', '    const double m = st->size;', 'a mark is drawn at the full size'),
    ('EM8', 'src/codec/svg/lower/lower_text.c', '    RING(0.3 * m, mk->mark_open);', '    RING(0.15 * m, mk->mark_open);', 'a circle is drawn as a dot'),
    # a segment break where white space collapses (design.md H21)
    ('NL1', 'src/codec/svg/lower/lower_text.c', '  if (back > 0 && glayinline_segment_break_removed(', '  if (back > 0) {\n    drop_character(t, at);\n    t->last_space = false;\n  }\n  if (0 && glayinline_segment_break_removed(', 'every line break is removed, as SVG 1.1 did'),
    ('NL2', 'src/codec/svg/lower/lower_text.c', '  return cp != 0x200B && guni_has_property', '  return guni_has_property', 'a zero width space is passed over beside a break, not asked about'),
    ('NL3', 'src/codec/svg/lower/lower_text.c', '  if (back > 0 && glayinline_segment_break_removed(', '  if (back > 0 && after == 0x200B && glayinline_segment_break_removed(', 'a break between two ideographs is a space'),
    ('NL4', 'src/codec/svg/lower/lower_text.c', '          t->open_break = t->count; /* the break is in', '          t->open_break = 0; /* the break is in', 'a break after a collapsible space is not looked at'),
    ('NL5', 'src/codec/svg/lower/lower_text.c', '    shift_position(&t->lists[i].start, at);\n', '\n', 'a span after a removed break loses the positions of its first character'),
    ('NL6', 'src/codec/svg/lower/lower_text.c', 't->styles[t->chars[at].style].content_language)', 'GLAYINLINE_CONTENT_LANGUAGE_UNSPECIFIED)', 'the content language is not asked'),
    # text-combine-upright (design.md H30f)
    ('TC2', TS, '          out->x = comb_start + (pg->y - pg->pen_y);\n          out->y = start_y + oy - (pg->x - line->baseline);', '          out->x = comb_start + (pg->y - pg->pen_y);\n          out->y = start_y + oy;', 'a composition is not centered across the column'),
    ('TC3', TS, '          out->advance = comb_first == SIZE_MAX ? em : 0;', '          out->advance = 0;', 'a composition takes no room along the column'),
    ('TC6', 'src/codec/svg/lower/lower_text.c', '      if (glyphs[g].squeeze != 0) {\n        /* A composition', '      if (glyphs[g].squeeze < 0) {\n        /* A composition', 'a compressed composition is drawn at full width'),
    ('TC7', 'src/codec/svg/lower/lower_text.c', '    if (gl->combined) {\n      units = 1;\n    }', '    if (gl->combined) {\n      units += 0;\n    }', 'a composition takes a mark for each of its characters'),
    ('TX11', 'src/codec/svg/lower/lower_text.c', '      else if (gvec_svg_node_element(node) && depth <= TEXT_DEPTH_MAX) {', '      else if (gvec_svg_node_element(node) && depth <= TEXT_DEPTH_MAX && elements < TEXT_DEPTH_MAX) {', 'the elements of a text past the 64th are not counted, so its arrays are too small'),
    # text-autospace and text-spacing-trim, read and kept (design.md, the CSS text properties)
    ('TS1', 'src/codec/svg/lower/lower_text.c', '        bits = AUTOSPACE_AUTO;', '        bits = AUTOSPACE_IDEOGRAPH_ALPHA;', 'text-autospace: auto is kept as ideograph-alpha'),
    ('TS2', 'src/codec/svg/lower/lower_text.c', '        bits |= AUTOSPACE_IDEOGRAPH_NUMERIC;', '        bits |= AUTOSPACE_IDEOGRAPH_ALPHA;', 'ideograph-numeric is kept as ideograph-alpha'),
    ('TS3', 'src/codec/svg/lower/lower_text.c', '      st->autospace |= bits;', '      st->autospace = bits;', 'replace alone loses the keywords of normal'),
    ('TS4', 'src/codec/svg/lower/lower_text.c', '      st->trim_kind = TRIM_ALL;', '      st->trim_kind = TRIM_AUTO;', 'text-spacing-trim: trim-all is kept as auto'),
    ('TS5', 'src/codec/svg/lower/lower_text.c', '        else if (word_is(word, n, "trim-adjacent")) {\n          st->trim_adjacent = TRIM_ADJACENT_TRIM;', '        else if (word_is(word, n, "trim-adjacent")) {\n          st->trim_adjacent = TRIM_ADJACENT_SPACE;', 'trim-adjacent of the computed text-spacing-trim is read as space-adjacent'),
    ('TS6', 'src/codec/svg/lower/lower_text.c', '          st->trim_end = TRIM_END_SPACE;\n        }\n        else if (word_is(word, n, "allow-end")', '          st->trim_end = TRIM_END_TRIM;\n        }\n        else if (word_is(word, n, "allow-end")', 'space-end is kept as trim-end'),
    ('TS7', 'src/codec/svg/lower/lower_text.c', '  if (st->autospace & AUTOSPACE_PUNCTUATION) {', '  if (false) {', 'text-autospace: punctuation is not refused'),
    ('TS8', 'src/codec/svg/lower/lower_text.c', '  st->autospace_size = v.kind == GVEC_SVG_STYLE_NUMBER ? v.number : 0.125;', '  st->autospace_size = 0.125;', 'text-autospace-size is not read'),
    ('TS9', 'src/codec/svg/lower/lower_text_shape.c', '  out->text_autospace_replace = (st->autospace & AUTOSPACE_REPLACE) != 0;', '  out->text_autospace_replace = false;', 'text-autospace: replace is not handed to the layout'),
    ('TS10', 'src/codec/svg/lower/lower_text_shape.c', '  out->text_autospace_size_set = true;', '  out->text_autospace_size_set = false;', 'text-autospace-size is not handed to the layout'),
    ('TS11', 'src/codec/svg/lower/lower_text_shape.c', '    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_POSITIONS;', '    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_NORMAL;', 'the three positions of text-spacing-trim are not handed to the layout'),
    ('TS12', 'src/codec/svg/lower/lower_text_shape.c', '    out->text_spacing_trim_adjacent = st->trim_adjacent == TRIM_ADJACENT_SPACE ? GLAYINLINE_TRIM_ADJACENT_SPACE : GLAYINLINE_TRIM_ADJACENT_TRIM;', '    out->text_spacing_trim_adjacent = GLAYINLINE_TRIM_ADJACENT_TRIM;', 'space-adjacent is handed over as trim-adjacent'),
    ('TS13', 'src/codec/svg/lower/lower_text_shape.c', '        : st->trim_start == TRIM_START_SPACE_FIRST ? GLAYINLINE_TRIM_START_SPACE_FIRST : GLAYINLINE_TRIM_START_SPACE;', '        : st->trim_start == TRIM_START_SPACE_FIRST ? GLAYINLINE_TRIM_START_SPACE : GLAYINLINE_TRIM_START_SPACE;', 'space-first is handed over as space-start'),
    ('TS14', 'src/codec/svg/lower/lower_text_shape.c', '        : st->trim_end == TRIM_END_SPACE ? GLAYINLINE_TRIM_END_SPACE : GLAYINLINE_TRIM_END_ALLOW;', '        : st->trim_end == TRIM_END_SPACE ? GLAYINLINE_TRIM_END_ALLOW : GLAYINLINE_TRIM_END_ALLOW;', 'space-end is handed over as allow-end'),
    ('TS15', 'src/codec/svg/lower/lower_text_shape.c', '    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_TRIM_ALL;', '    out->text_spacing_trim = GLAYINLINE_TEXT_SPACING_TRIM_NORMAL;', 'trim-all is handed over as normal'),
    ('TS16', 'src/codec/svg/style/svg_get.c', '    adjacent = "space-adjacent";\n    end = "space-end";', '    adjacent = "space-adjacent";\n    end = "allow-end";', 'the computed value of space-all ends in allow-end'),
    ('TS17', 'src/codec/svg/style/svg_get.c', 'has_word(specified, "trim-end") ? "trim-end" : has_word(specified, "space-end") ? "space-end" : "allow-end";', 'has_word(specified, "trim-end") ? "trim-end" : "allow-end";', 'the computed value of space-end is allow-end'),
    ('TS18', 'src/codec/svg/style/svg_registry.c', '      char * group = spacing_word_is_autospace(word, n) ? autospace : trim;', '      char * group = trim;', 'the shorthand text-spacing gives every keyword to text-spacing-trim'),
    ('TS19', 'src/codec/svg/style/svg_registry.c', '    memcpy(autospace, "no-autospace", 12);\n    autospace_length = 12;', '    memcpy(autospace, "normal", 6);\n    autospace_length = 6;', 'text-spacing: none leaves text-autospace at normal'),
    # What a span hands the paragraph layout of the spacing properties, and the boundary between two spans (CSS Text 4: the innermost element that contains it)
    ('SPB1', 'src/codec/svg/lower/lower_text_shape.c', '    spacing_of(before ? boundary_style(t, before, st) : st, &styles[k].start_boundary);', '    spacing_of(before ? before : st, &styles[k].start_boundary);', 'the boundary between two spans has the values of the span before it'),
    ('SPB2', 'src/codec/svg/lower/lower_text_shape.c', '    spacing_of(before ? boundary_style(t, before, st) : st, &styles[k].start_boundary);', '    (void) before;\n    spacing_of(st, &styles[k].start_boundary);', 'the boundary between two spans has the values of the span after it'),
    ('SPB3', 'src/codec/svg/lower/lower_text_shape.c', '  return before;\n}\n\n/* The paragraph\'s options.', '  return &t->styles[0];\n}\n\n/* The paragraph\'s options.', 'the boundary between two spans has the values of the text element, however deep the spans are'),
    ('SPB4', 'src/codec/svg/lower/lower_text_shape.c', '  out->text_autospace_set = true;', '  out->text_autospace_set = false;', 'a span does not give text-autospace of its own element'),
    ('SPB5', 'src/codec/svg/lower/lower_text_shape.c', '  out->text_spacing_trim_set = true;', '  out->text_spacing_trim_set = false;', 'a span does not give text-spacing-trim of its own element'),
    ('SPB6', 'src/codec/svg/lower/lower_text_shape.c', '  spacing_of(st, &out->spacing); /* the element\'s own', '  /* the element\'s own', 'a span gives no spacing values of its own, nor a boundary of its own'),
    ('SPB7', 'src/codec/svg/lower/lower_text_shape.c', '    out->text_spacing_trim_start = st->trim_start == TRIM_START_TRIM ? GLAYINLINE_TRIM_START_TRIM', '    out->text_spacing_trim_start = st->trim_start == TRIM_START_TRIM + 7 ? GLAYINLINE_TRIM_START_TRIM', 'trim-start of a span is handed over as space-start'),
    ('SPB8', 'src/codec/svg/lower/lower_text_shape.c', '    out->text_spacing_trim_end = st->trim_end == TRIM_END_TRIM ? GLAYINLINE_TRIM_END_TRIM', '    out->text_spacing_trim_end = st->trim_end == TRIM_END_TRIM + 7 ? GLAYINLINE_TRIM_END_TRIM', 'trim-end of a span is handed over as allow-end'),
    ('SPB9', 'src/codec/svg/lower/lower_text.c', '  st->depth = parent ? parent->depth + 1 : 0;', '  st->depth = parent ? 1 : 0;', 'the spans nested two deep are as deep as the ones nested one deep'),
    # The content language a span hands the paragraph layout (the class of the colon and dot marks of CJK text under text-spacing-trim)
    ('LCL1', 'src/codec/svg/lower/lower_text_shape.c', '  out->content_language = st->content_language;\n', '', 'the content language of a span is not handed to the layout'),
    ('LCL2', 'src/codec/svg/lower/lower_text.c', '  st->content_language = content_language_of(tag, n);\n', '', 'the content language of a span is not read from its lang'),
    ('LCL3', 'src/codec/svg/lower/lower_text.c', '    return GLAYINLINE_CONTENT_LANGUAGE_JAPANESE;', '    return GLAYINLINE_CONTENT_LANGUAGE_UNSPECIFIED;', 'ja is no language of the layout'),
    ('LCL4', 'src/codec/svg/lower/lower_text.c', '    return GLAYINLINE_CONTENT_LANGUAGE_KOREAN;', '    return GLAYINLINE_CONTENT_LANGUAGE_UNSPECIFIED;', 'ko is no language of the layout'),
    ('LCL5', 'src/codec/svg/lower/lower_text.c', '    if (len == 4 && strncasecmp(sub, "Hant", 4) == 0) {', '    if (len == 4 && strncasecmp(sub, "Hanx", 4) == 0) {', 'the script Hant is not Traditional Chinese'),
    ('LCL6', 'src/codec/svg/lower/lower_text.c', '    if (len == 4 && strncasecmp(sub, "Hans", 4) == 0) {', '    if (len == 4 && strncasecmp(sub, "Hanx", 4) == 0) {', 'the script Hans does not outrank a Traditional region'),
    ('LCL7', 'src/codec/svg/lower/lower_text.c', 'strncasecmp(sub, "TW", 2) == 0 ||', 'strncasecmp(sub, "XX", 2) == 0 ||', 'the region TW is not Traditional Chinese'),
    ('LCL8', 'src/codec/svg/lower/lower_text.c', '|| strncasecmp(sub, "HK", 2) == 0 ||', '|| strncasecmp(sub, "XX", 2) == 0 ||', 'the region HK is not Traditional Chinese'),
    ('LCL9', 'src/codec/svg/lower/lower_text.c', '|| strncasecmp(sub, "MO", 2) == 0)) {', '|| strncasecmp(sub, "XX", 2) == 0)) {', 'the region MO is not Traditional Chinese'),
    ('LCL10', 'src/codec/svg/lower/lower_text.c', '    if (len == 1) {\n      break;', '    if (len == 100) {\n      break;', 'what follows a singleton is read as a script or a region'),
    ('LCL11', 'src/codec/svg/lower/lower_text.c', '  if (k == 2 && strncasecmp(tag, "ko", 2) == 0) {', '  if (strncasecmp(tag, "ko", 2) == 0) {', 'a tag that begins with the letters of ko is Korean'),
    ('LCL12', 'src/codec/svg/lower/lower_text.c', "  size_t k = 0;\n  while (k < n && tag[k] != '-' && tag[k] != '_') {\n    k++;\n  }\n  if (k == 2 && strncasecmp(tag, \"ja\", 2) == 0) {", "  size_t k = 0;\n  while (k < n && tag[k] != '-') {\n    k++;\n  }\n  if (k == 2 && strncasecmp(tag, \"ja\", 2) == 0) {", 'an underscore does not end the primary language subtag'),
    ('LCL13', 'src/codec/svg/lower/lower_text.c', '  return traditional_region ? GLAYINLINE_CONTENT_LANGUAGE_CHINESE_TRADITIONAL : GLAYINLINE_CONTENT_LANGUAGE_CHINESE_SIMPLIFIED;', '  (void) traditional_region;\n  return GLAYINLINE_CONTENT_LANGUAGE_CHINESE_SIMPLIFIED;', 'a Traditional region is read as Simplified Chinese'),
    ('LCL14', 'src/codec/svg/lower/lower_text.c', '    if (len == 4 && strncasecmp(sub, "Hant", 4) == 0) {\n      return GLAYINLINE_CONTENT_LANGUAGE_CHINESE_TRADITIONAL;', '    if (len == 4 && strncasecmp(sub, "Hant", 4) == 0) {\n      return GLAYINLINE_CONTENT_LANGUAGE_CHINESE_SIMPLIFIED;', 'Hant is read as Simplified Chinese'),
    ('BL1', 'src/codec/svg/lower/lower_text.c', '        if (glyphs[k].id == GFNT_GLYPH_NONE) {', '        if (0) {', 'a glyph the face does not have is handed to the scene'),
    ('BL2', 'src/codec/svg/lower/lower_text.c', "    const bool tab = cp == '\\t' && preserve == 2;", '    const bool tab = false;', 'a kept tab is a space'),
    ('BL2', 'src/codec/svg/lower/lower_text.c', "    const bool tab = cp == '\\t' && preserve == 2;", "    const bool tab = cp == '\\t' && preserve != 0;", 'a tab that xml:space turns into a space goes to a stop'),
    ('BL7', 'src/codec/svg/lower/lower_text_shape.c', "    if (found) {\n      pages[face_count] = page;\n      faces[face_count++] = face;\n    }\n  }\n  if (face_count == 0) {\n    *kept = false;", "  }\n  if (face_count == 0) {\n    *kept = false;", 'a span whose characters no font has is refused'),
    ('BL3', 'src/codec/svg/lower/lower_text_shape.c', "        out->id = t->chars[ch].tab || t->chars[ch].newline || (pg->glyph == 0 && layout_character(t->chars[ch].cp, false) == ' ')", '        out->id = t->chars[ch].tab || t->chars[ch].newline', 'a space no font has is drawn as the box of a missing glyph'),
    ('BL8', 'src/codec/svg/lower/lower_walk.c', '#define PIECE_NODES 3', '#define PIECE_NODES 2', 'an emboldened and stroked text has room for two of its three nodes'),
    ('BL9', 'src/codec/svg/lower/lower_text_shape.c', 't->vertical && t->styles[0].orientation != 2 ? 1 : 0;', 't->vertical ? 1 : 0;', 'a sideways column is set on the central baseline'),
    ('BL10', 'src/codec/svg/lower/lower_text.c', "&ask, ' ', &face, &found, NULL, NULL);", "&ask, t.chars[dec->start].cp, &face, &found, NULL, NULL);\n      if (r == GVEC_OK && !found) {\n        continue;\n      }", 'a line is placed by the font of its first character, and not drawn where none has it'),
    ('BL10', 'src/codec/svg/lower/lower_text.c', '        face = glyphs[ga].face;', '        face = NULL;', 'text of a font without a space has no line'),
    ('BL4', 'src/codec/svg/lower/lower_text_shape.c', '    for (size_t away = 0; blank && face_count == 0 && away < NEIGHBOR_REACH; away++) {', '    for (size_t away = NEIGHBOR_REACH; blank && face_count == 0 && away < NEIGHBOR_REACH; away++) {', 'a span of spaces that no font has is refused, and its room is lost'),
    ('BL5', 'src/codec/svg/lower/lower_text.c', 'tpp->offset) + (t.chars[i].has_x ? t.chars[i].x : 0);', 'tpp->offset) * (t.chars[i].has_x ? 0 : 1) + (t.chars[i].has_x ? t.chars[i].x : 0);', 'an x on a path replaces its startOffset'),
    ('H34A', 'src/codec/svg/lower/lower_fonts.c', '  if (!ctx->page_fonts || !count) {', '  if (!ctx->page_fonts || count) {', 'the fonts of the page are not asked'),
    ('H34A', 'src/codec/svg/lower/lower_fonts.c', '  if (of_page.face && !(*found && of_page.fallback)) {', '  if (of_page.face) {', 'what the page falls back on hides a family the document defines'),
    ('H34A', 'src/codec/svg/lower/lower_fonts.c', '  query.family_count = count;', '  query.family_count = ask->family_count;', 'a family of the page named after one the document defines is taken for its text'),
    ('H34A', 'src/codec/svg/lower/lower_fonts.c', '    at = own * RANK_BAND + (of_page.order', '    at = own * RANK_BAND + 0 * (of_page.order', "a character is in the page's face the text met first, not the one it prefers"),
    ('H34A', 'src/codec/svg/lower/lower_text_shape.c', '      value = (double) page->axes[a] / 65536.0;', '      value = (double) axis.def / 65536.0;', 'a face of the page is not where its rule puts it on its axes'),
    ('H34A', 'src/codec/svg/lower/lower_text_shape.c', '  if (!page->axes && page->variation) {', '  if (!page->axes && page->variation && false) {', 'a normalized place on the axes is not read'),
    ('H34A', 'src/codec/svg/lower/lower_text_shape.c', '      memcpy(all + rules, features, feature_count * sizeof *all);\n      each[k] = all;', '      memcpy(all + rules, features, feature_count * sizeof *all);\n      each[k] = all + rules;', "a rule's features are not applied"),
    ('H34A', 'src/codec/svg/lower/lower_walk.c', 'ctx->options->page_font && !ctx->document->image && ', 'ctx->options->page_font && ', "an SVG image sees the page's fonts"),
    ('H34A', 'src/codec/svg/lower/lower_walk.c', '(parent->page_fonts || has_sheet(ctx->document)', '(has_sheet(ctx->document)', "the units of an SVG image are read of the page's fonts"),
    ('H34A', 'src/codec/svg/style/svg_fonthooks.c', '  *px = q->size_px * em * adjusted(face);', '  *px = q->size_px * em;', 'size-adjust does not scale the units of its face'),
    ('KL1', 'src/codec/svg/lower/lower_text.c', '    r = gvec_lw_text_lines(&t, inst);', '    r = GVEC_OK;', 'kept line feeds and tabs of text that is not wrapped have no lines and no stops'),
    ('KL2', 'src/codec/svg/lower/lower_text.c', '      else if (t.chars[i].line_start) {\n        pen_x = t.chars[i].css_x + moved_x;', '      else if (t.chars[i].line_start) {\n        pen_x = t.chars[i].css_x + 0 * moved_x;', 'a later line forgets how far x and dx moved the text'),
    ('KL3', 'src/codec/svg/lower/lower_text.c', '        pen_y = t.chars[i].css_y + moved_y;', '        pen_y = t.chars[i].css_y + 0 * moved_y;', 'a later line forgets how far y and dy moved the text'),
    ('KL4', 'src/codec/svg/lower/lower_text.c', '        moved_x += t.chars[k].dx;', '        moved_x += 0;', 'dx does not reach the next line'),
    ('KL5', 'src/codec/svg/lower/lower_text.c', '        pen_y = c->css_y - path_first_y + path_moved_y;', '        pen_y = 0 * (c->css_y - path_first_y + path_moved_y);', 'the lines of a text on a path are all on the path'),
    ('KL6', 'src/codec/svg/lower/lower_text.c', '&& !tp_index; /* "ignored', '; /* "ignored', 'the y of a character on a path moves the lines after it'),
    ('KL8', 'src/codec/svg/lower/lower_text_flow.c', '    if (!breaks) {', '    if (true || !breaks) {', 'a textLength over a forced break is applied'),
    ('KL10', 'src/codec/svg/lower/lower_text_shape.c', '  const double width = st->tab_length ? st->tab_size : st->tab_size * space;', '  const double width = st->tab_length ? st->tab_size : 8 * space;', 'a number in tab-size is always 8'),
    ('KL11', 'src/codec/svg/lower/lower_text_shape.c', '      if (width == opts.tab_width || ', '      if (true || width == opts.tab_width || ', 'tab-size of a span is that of the text'),
    ('KL12', 'src/codec/svg/lower/lower_text_shape.c', '          ox += out->advance + out->trail - pg->advance;', '          ox += 0;', 'a tab in a chunk that begins inside its line measures from the chunk'),
    ('KL14', 'src/codec/svg/lower/lower_text.c', '    while (ch_end > gl->ch + 1 && t->chars[ch_end - 1].newline) {', '    while (0) {', 'an emphasis mark before a line feed is centered on the letter and the line feed'),
    ('KL13', 'src/codec/svg/lower/lower_text_shape.c', '  return !(width > 1.0 / 1024) ? 1.0 / 1024 :', '  return !(width > 1.0 / 1024) ? 0 :', 'tab-size 0 is the default of the layout'),
]


# The text-diff gate (tools/text-diff, `make check-text-diff`): defects planted in the text lowering that change what the layout makes, each
# of which must make the gate fail with a difference it reports, and so need no unit test to see them. (rule, file, text, replacement, what)
WRAP = "src/codec/svg/lower/lower_text_flow.c"
AREA = "src/codec/svg/lower/lower_text_area.c"
TEXT_DIFF_PLANTS = [
    ("TF1", TS, "        ox += t->chars[ch].dx;\n        oy += t->chars[ch].dy;\n        t->chars[ch].dx = t->chars[ch].dy = 0;",
     "        ox += t->chars[ch].dx + 0.25;\n        oy += t->chars[ch].dy;\n        t->chars[ch].dx = t->chars[ch].dy = 0;",
     "every glyph of a chunk is a quarter unit to the right of where the pen is"),
    ("TF1", TX, "        list[drawn].x = glyphs[k].x;", "        list[drawn].x = glyphs[k].x + 0.125;",
     "a glyph is put in the scene an eighth of a unit from where the layout placed it"),
    ("TF2", TS, "        t->chars[ch].dx = t->chars[ch].dy = 0; /* A character shaped into several glyphs moves the pen once. */",
     "        t->chars[ch].dx = t->chars[ch].dy = 0; /* A character shaped into several glyphs moves the pen once. */\n        if (g + 1 == run->glyph_count && run->glyph_count > 3) {\n          (*glyph_count)--;\n          continue;\n        }",
     "the last glyph of a run of more than three is dropped"),
    ("TF3", AREA, 'return gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_TEXT, "a shape-inside of a value this does not read',
     'return gvec_lw_refuse(ctx, gvec_svg_instance_element(inst), GVEC_LOWER_STYLE, "a shape-inside of a value this does not read',
     "a refusal has the reason of another kind"),
    ("TF3", AREA, '"a shape-inside of a value this does not read (outside-shape, an image, display)"', '"a shape-inside of a value this does not read"',
     "a refusal says something else"),
    ("TF4", WRAP, "    r = gvec_lw_text_para_glyphs(t, &part_of(parts, li)->para, line, 0, n, 0, shift_along, frame[li] + shift_block, &pen_x, &pen_y, glyphs, &glyph_count, glyph_capacity);",
     "    r = gvec_lw_text_para_glyphs(t, &part_of(parts, li)->para, line, 0, n, 0, shift_along, frame[li] + shift_block + 0.5, &pen_x, &pen_y, glyphs, &glyph_count, glyph_capacity);",
     "a wrapped line is half a unit lower than the layout put its box"),
    ("TF7", TS, "    for (size_t w = 0; w < (cp == 0xAD ? 3u : 1u); w++) {", "    for (size_t w = 0; w < 1u; w++) {",
     "the hyphen of a soft hyphen is not looked for in the faces of the family list"),
]


class Harness:
    """What every plant of a run shares: the library's objects and the programs, each built once.

    The programs are linked against a shared library made of the library's own sources, compiled without -fvisibility=hidden so that the
    tests reach the internal functions they reach in the archive. A plant then costs one compile and one link of that library: the
    programs find the planted one by LD_LIBRARY_PATH, and one that does not find it does not start, which is no verdict."""

    def __init__(self, work, jobs, memory):
        self.work, self.jobs, self.memory = work, jobs, memory
        self.cc = env("PLANT_CC")
        self.cflags = " ".join(f for f in env("PLANT_CFLAGS").split() if f != "-fvisibility=hidden")
        self.ld_path = env("PLANT_LD_PATH")
        self.objects = {}  # source path: object
        self.programs = []  # (name, command)
        self.seconds = {}  # name: what the control took
        self.caught_by = {}  # source path: {name: plants of that file the program has caught so far}
        self.lock = threading.Lock()

    def compile(self, path, source_file, obj):
        os.makedirs(os.path.dirname(obj), exist_ok=True)
        # From the original directory's view of relative includes.
        return run("%s %s -I%s -c %s -o %s" % (self.cc, self.cflags, os.path.join(ROOT, os.path.dirname(path)), source_file, obj), cwd=ROOT)

    def link(self, directory, objects):
        defs = "-Wl,-z,defs" if sys.platform.startswith("linux") else ""
        return run("%s -shared -o %s/libplanted.so %s %s %s" % (env("PLANT_CXX"), directory, " ".join(objects), defs, env("PLANT_LDFLAGS")), cwd=ROOT)

    def build(self, with_tests, with_dump):
        """Build the objects, the unplanted library and the programs. Exits with the log when something does not build."""
        base = os.path.join(self.work, "base")
        os.makedirs(base, exist_ok=True)
        with concurrent.futures.ThreadPoolExecutor(self.jobs) as pool:
            def all_of(tasks):
                for name, r in pool.map(lambda t: (t[0], t[1]()), tasks):
                    if r.returncode != 0:
                        sys.exit("check-planted: %s does not build, so no plant can be judged:\n%s" % (name, r.stdout))

            for path in env("PLANT_SOURCES").split():
                self.objects[path] = os.path.join(base, "obj", path[:-2] + ".o")
            all_of([(p, lambda p=p, o=o: self.compile(p, p, o)) for p, o in self.objects.items()])
            all_of([("the library", lambda: self.link(base, self.objects.values()))])
            links = []
            library = "-L%s -lplanted %s" % (base, env("PLANT_LDFLAGS"))
            if with_tests:
                for t in env("PLANT_TEST_OBJS").split():
                    name = os.path.basename(t)[:-2]
                    exe = os.path.join(base, name)
                    links.append((name, "%s -o %s %s %s" % (env("PLANT_CXX"), exe, t, library)))
                    self.programs.append((name, "%s --gtest_brief=1 --gtest_fail_fast" % exe))
                for target in ("load", "style"):
                    name = "replay_" + target
                    exe = os.path.join(base, name)
                    links.append((name, "%s %s -Itests/fuzz -o %s tests/fuzz/fuzz_%s.c tests/fuzz/replay_main.c %s"
                                  % (self.cc, env("PLANT_CCFLAGS"), exe, target, library)))
                    directory = os.path.join("tests/fuzz/corpus", target)
                    corpus = sorted(os.path.join(directory, f) for f in os.listdir(os.path.join(ROOT, directory)))
                    self.programs.append((name, "%s %s" % (exe, " ".join(corpus))))
            if with_dump:
                self.dump = os.path.join(base, "text_dump")
                links.append(("the dump tool", "%s %s -o %s tools/text-diff/dump.c %s" % (self.cc, env("PLANT_CCFLAGS"), self.dump, library)))
            all_of([(n, lambda c=c: run(c, cwd=ROOT)) for n, c in links])
        return base

    def execute(self, directory, command, timeout):
        # The address space is bounded, so that a plant that takes memory without end is refused some, and does not have the system kill
        # a program of another plant in its place.
        return run("ulimit -v %d; LD_LIBRARY_PATH='%s:%s' exec %s" % (self.memory * 1024, directory, self.ld_path, command), cwd=ROOT, timeout=timeout)

    def control(self, base):
        """Run every program on the unplanted library, and keep the time each takes. Returns the failures."""
        def one(program):
            begun = time.monotonic()
            r = self.execute(base, program[1], 900)
            self.seconds[program[0]] = time.monotonic() - begun
            return "" if r.returncode == 0 else "%s: exit %d\n%s\n" % (program[0], r.returncode, r.stdout[-3000:])

        with concurrent.futures.ThreadPoolExecutor(self.jobs) as pool:
            return "".join(pool.map(one, self.programs))

    def plant(self, directory, sources):
        """Build the library with `sources` ({path: text}) in place of the originals. Returns None, or why it does not build."""
        objects = dict(self.objects)
        for path, text in sources.items():
            planted = os.path.join(directory, path)
            os.makedirs(os.path.dirname(planted), exist_ok=True)
            with open(planted, "w") as h:
                h.write(text)
            objects[path] = planted[:-2] + ".o"
            r = self.compile(path, planted, objects[path])
            if r.returncode != 0:
                return "compile failed:\n" + r.stdout
        if os.environ.get("PLANT_BUILD_ONLY"):
            return None
        r = self.link(directory, objects.values())
        return None if r.returncode == 0 else "link failed:\n" + r.stdout

    def order(self, paths):
        """The programs, the likeliest to see a defect in `paths` first: those that caught one there already, then the quickest."""
        with self.lock:
            hits = {name: sum(self.caught_by.get(p, {}).get(name, 0) for p in paths) for name, _ in self.programs}
        return sorted(self.programs, key=lambda p: (-hits[p[0]], self.seconds.get(p[0], 0)))

    def judge(self, name, sources, limit):
        """Plant `sources` and run the programs until one fails. Returns (verdict, detail).

        A program that is cut off at a time limit has not failed: the others are still asked, and when none of them fails the verdict is
        LIMIT, which is not CAUGHT."""
        directory = os.path.join(self.work, name)
        try:
            why = self.plant(directory, sources)
            if why:
                return UNBUILT, why
            if os.environ.get("PLANT_BUILD_ONLY"):
                return CAUGHT, "nothing: it was only compiled"
            end = time.monotonic() + limit
            cut = []
            for program, command in self.order(sources):
                left = end - time.monotonic()
                if left <= 0:
                    return LIMIT, "%g s for the plant; cut off: %s" % (limit, ", ".join(cut) or "none")
                r = self.execute(directory, command, min(left, 10 + 10 * self.seconds.get(program, 0)))
                if r.returncode == TIMED_OUT:
                    cut.append(program)
                elif r.returncode in (126, 127):
                    return UNBUILT, "%s does not start:\n%s" % (program, r.stdout[-2000:])
                elif r.returncode == -signal.SIGKILL:
                    cut.append(program + " (killed)")  # not by this script, and no program kills itself: the system was out of memory
                elif r.returncode != 0:
                    with self.lock:
                        for p in sources:
                            hits = self.caught_by.setdefault(p, {})
                            hits[program] = hits.get(program, 0) + 1
                    return CAUGHT, "%s (%s)" % (program, failure(r))
            return (LIMIT, "cut off: " + ", ".join(cut)) if cut else (MISSED, "every program passes")
        finally:
            shutil.rmtree(directory, ignore_errors=True)

    def judge_text(self, name, sources, limit, classify=None, expect_pass=False):
        """Plant `sources` and run the text-diff gate. Caught means that the gate said what it should: a failure that names a difference, or,
        with `expect_pass`, a pass."""
        directory = os.path.join(self.work, name)
        try:
            os.makedirs(directory, exist_ok=True)
            why = self.plant(directory, sources)
            if why:
                return UNBUILT, why
            if os.environ.get("PLANT_BUILD_ONLY"):
                return CAUGHT, "nothing: it was only compiled"
            command = "python3 tools/text-diff/gate.py check --dump %s --out %s" % (self.dump, os.path.join(directory, "out"))
            if classify:
                command += " --classify %s" % classify
            r = self.execute(directory, command, limit)
            if r.returncode == TIMED_OUT:
                return LIMIT, "%g s for the text-diff gate" % limit
            names_a_difference = any(word in r.stdout for word in ("UNCLASSIFIED", "STALE", "FAIL"))
            if (r.returncode == 0) != expect_pass or (r.returncode != 0 and not names_a_difference):
                return MISSED, "the text-diff gate exits %d, expected %s\n%s" % (r.returncode, "a pass" if expect_pass else "a failure that names a difference", r.stdout[-1500:])
            return CAUGHT, "the text-diff gate"
        finally:
            shutil.rmtree(directory, ignore_errors=True)


CAUGHT, MISSED, LIMIT, UNBUILT = "caught", "MISSED", "TIME LIMIT", "NOT BUILT"
TIMED_OUT = "timed out"


def failure(r):
    """What a program that failed died of, or the first test that failed in it."""
    if r.returncode < 0:
        running = re.findall(r"^\[ RUN      \] (\S+)", r.stdout, re.M)
        return " ".join(["signal %d" % -r.returncode] + running[-1:])
    failed = re.search(r"^\[  FAILED  \] ([^\s,]+)", r.stdout, re.M)
    return failed.group(1) if failed else "exit %d" % r.returncode


def say(text):
    """One write, at once: a run that is stopped has said what it knew, and two verdicts never share a line."""
    sys.stdout.write(text + "\n")
    sys.stdout.flush()


def planted_sources(edits):
    """The texts of the files `edits` (a list of (file, old, new)) change, with the edits made. The anchors were checked before."""
    sources = {}
    for path, old, new in edits:
        text = sources.get(path) or read(path)
        if text.count(old) != 1:
            sys.exit("check-planted: the text to plant in %s occurs %d times, not once:\n%s" % (path, text.count(old), old))
        sources[path] = text.replace(old, new)
    return sources


def read(path):
    with open(os.path.join(ROOT, path)) as h:
        return h.read()


def harness_checks(h):
    """The harness itself: a plant that does not compile, and one that never ends, must not count as caught. Returns what is wrong."""
    path = "src/core/core.c"
    wrong = []
    for name, text, want in (
            ("a file that does not compile", "\n#error planted\n", UNBUILT),
            ("a library that never ends its start", "\n__attribute__((constructor)) static void planted_spin(void) {\n  static volatile int planted_go = 1;\n  while (planted_go) {\n  }\n}\n", LIMIT)):
        verdict, detail = h.judge("harness", {path: read(path) + text}, 2)
        if verdict != want:
            wrong.append("%s is reported as %s, not %s: %s" % (name, verdict, want, detail))
    return wrong


def text_controls(h, limit):
    """The text-diff gate on what is not a plant: the unplanted library passes; an entry of the classification that accepts nothing fails; a
    planted shift that an entry accepts passes. Returns what is wrong."""
    # The real classification, with one more entry: the library's own differences from the reference are accepted by it, so what the gate says of the
    # planted entry is all that changes.
    real = read("tests/ref-text/classify.tsv")
    stale = os.path.join(h.work, "stale.tsv")
    accepted = os.path.join(h.work, "accepted.tsv")
    with open(stale, "w") as f:
        f.write(real + "cases/g01-caps-small-banned\tdiag:0\tTF\tany\tnothing differs there on the unplanted library\t2026-12-01\n")
    # The entries of the real classification that name the scene's glyphs (`pg`) are left out of this one: the planted shift is beyond their tolerance, so
    # they would accept nothing in it and be stale, and what is shown is that an entry that accepts the shift makes the gate pass.
    kept = "".join(l + "\n" for l in real.splitlines() if not (len(l.split("\t")) > 1 and l.split("\t")[1].split(".")[0] in ("pg", "T0/pg")))
    with open(accepted, "w") as f:
        f.write(kept + "*\tpg\tTF\tany\tthe planted scene shift, accepted\t2026-12-01\n")
    shift = [(TX, "        list[drawn].x = glyphs[k].x;", "        list[drawn].x = glyphs[k].x + 0.125;")]
    wrong = []
    for name, edits, classify, expect_pass, what in (
            ("control", [], None, True, "the unplanted library passes the text-diff gate"),
            ("TF5", [], stale, False, "a classification entry that accepts no difference is stale and fails the gate"),
            ("TF6", shift, accepted, True, "a planted shift that a classification entry accepts passes")):
        verdict, detail = h.judge_text("text-" + name, planted_sources(edits), limit, classify, expect_pass)
        if verdict == CAUGHT:
            say("  ok   %s: %s" % (name, what))
        else:
            wrong.append("%s (%s): %s: %s" % (name, what, verdict, detail))
    return wrong


def env(name):
    value = os.environ.get(name)
    if value is None:
        sys.exit("check-planted: %s is not set; run this through make check-planted" % name)
    return value


def number(name, default):
    value = os.environ.get(name) or default
    try:
        value = int(value)
    except ValueError:
        value = 0
    if value < 1:
        sys.exit("check-planted: %s is a whole number from 1, not %s" % (name, os.environ.get(name)))
    return value


def run(cmd, timeout=None, **kw):
    # Its own process group, so that a run that is cut off at the timeout takes everything it started with it: killing only the
    # shell leaves the runaway test spinning on a core for as long as the machine is up.
    proc = subprocess.Popen(cmd, shell=True, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, errors="replace", start_new_session=True, **kw)
    try:
        out, _ = proc.communicate(timeout=timeout)
        return subprocess.CompletedProcess(cmd, proc.returncode, out, None)
    except subprocess.TimeoutExpired:
        try:
            os.killpg(proc.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        out, _ = proc.communicate()
        return subprocess.CompletedProcess(cmd, TIMED_OUT, out or "", None)


def stale_anchors(cases):
    """The plants whose text is not in the source exactly once: a stale anchor found now, not hours into a run."""
    stale = []
    cache = {}
    for rule, edits, _ in cases:
        for path, old, _new in edits:
            if path not in cache:
                cache[path] = read(path)
            count = cache[path].count(old)
            if count != 1:
                stale.append("%s: %s occurs %d times" % (rule, path, count))
    return stale


def main():
    text_plants = [(rule, [(path, old, new)], what) for rule, path, old, new, what in TEXT_DIFF_PLANTS]
    everything = [(rule, [(path, old, new)], what) for rule, path, old, new, what in PLANTS] + PAIRED + text_plants
    stale = stale_anchors(everything)
    if stale:
        print("check-planted: %d plants name text that is not in the source exactly once:\n  %s" % (len(stale), "\n  ".join(stale)), file=sys.stderr)
        return 1
    if os.environ.get("PLANT_ANCHORS_ONLY"):
        print("check-planted: all %d plants name text that is in the source exactly once" % len(everything))
        return 0
    cases = list(everything)
    only = os.environ.get("PLANT_ONLY")  # rule prefixes with commas between, to rerun the plants of some rules while writing them
    if only:
        cases = [c for c in cases if c[0].startswith(tuple(only.split(",")))]
    # A change to some files is held to the plants in those files: a comma-separated list of source paths, as the plants name them.
    files = os.environ.get("PLANT_FILES")
    if files:
        wanted = set(files.split(","))
        cases = [c for c in cases if any(edit[0] in wanted for edit in c[1])]
    listed = len(cases)
    # One slice of the list, so that several runs side by side go through it once.
    shard = os.environ.get("SHARD") or "1/1"
    match = re.fullmatch(r"(\d+)/(\d+)", shard)
    if not match or not 1 <= int(match.group(1)) <= int(match.group(2)):
        sys.exit("check-planted: SHARD is I/N with I from 1 to N, not %s" % shard)
    at, of = int(match.group(1)), int(match.group(2))
    cases = cases[at - 1::of]
    if not cases:
        print("check-planted: no plant is selected", file=sys.stderr)
        return 1
    limit = number("PLANT_SECONDS", 300)
    said_limit = bool(os.environ.get("PLANT_SECONDS"))
    build_only = bool(os.environ.get("PLANT_BUILD_ONLY"))
    is_text = [any(c is t for t in text_plants) for c in cases]
    with_text = any(is_text)

    work = env("PLANT_WORK")
    if of > 1:
        work += "-%d-of-%d" % (at, of)
    shutil.rmtree(work, ignore_errors=True)
    h = Harness(work, number("JOBS", len(os.sched_getaffinity(0)) if hasattr(os, "sched_getaffinity") else os.cpu_count() or 1), number("PLANT_MEMORY", 2048))
    base = h.build(not all(is_text) and not build_only, with_text and not build_only)
    if not build_only:
        failures = h.control(base)
        if failures:
            print("check-planted: the control (no plant) fails, so no plant can be judged:\n" + failures, file=sys.stderr)
            return 1
        # A plant no quick program catches runs them all, one after another, so the default grows with what they take here.
        if not said_limit:
            limit += int(3 * sum(h.seconds.values()))
        say("  ok   control: the unplanted library passes every test and the replay (%.0f s in all); a plant has %d s" % (sum(h.seconds.values()), limit))
        wrong = harness_checks(h) if h.programs else []
        wrong += text_controls(h, limit) if with_text else []
        if wrong:
            print("check-planted: the controls do not hold, so no plant can be judged:\n  " + "\n  ".join(wrong), file=sys.stderr)
            return 1

    def one(n):
        rule, edits, what = cases[n]
        begun = time.monotonic()
        judge = h.judge_text if is_text[n] else h.judge
        verdict, detail = judge("plant-%03d" % n, planted_sources(edits), limit)
        seconds = time.monotonic() - begun
        if verdict == CAUGHT:
            say("  ok   %-4s %s: caught by %s (%.1f s)" % (rule, what, detail, seconds))
        else:
            say("check-planted: %s %s: %s (%.1f s)\n%s" % (verdict, rule, what, seconds, detail))
        return verdict

    with concurrent.futures.ThreadPoolExecutor(h.jobs) as pool:
        verdicts = list(pool.map(one, range(len(cases))))
    shutil.rmtree(work, ignore_errors=True)
    counts = [verdicts.count(v) for v in (CAUGHT, MISSED, LIMIT, UNBUILT)]
    say("check-planted: shard %d/%d: %d of %d plants %s: %d %s, %d missed, %d at the time limit, %d not built"
        % (at, of, sum(counts), listed, "compiled" if build_only else "run", counts[0], "built" if build_only else "caught", counts[1], counts[2], counts[3]))
    return 0 if counts[0] == len(cases) else 1


if __name__ == "__main__":
    sys.exit(main())
