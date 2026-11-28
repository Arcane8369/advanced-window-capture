#!/usr/bin/env python3
"""生成一个只含 Advanced Window Capture 源的 OBS 场景集合，用于 portable 模式回归测试。

用法：
    python tests/make-test-scene.py <输出目录>/awc-test.json [--audio]
"""
import json
import os
import sys
import uuid


def item(name, source_uuid, iid):
    return {
        "name": name, "source_uuid": source_uuid, "visible": True, "locked": False,
        "rot": 0.0,
        "scale_ref": {"x": 1920.0, "y": 1080.0}, "align": 5, "bounds_type": 0,
        "bounds_align": 0, "bounds_crop": False, "crop_left": 0, "crop_top": 0,
        "crop_right": 0, "crop_bottom": 0, "id": iid,
        "pos": {"x": 0.0, "y": 0.0}, "pos_rel": {"x": 0.0, "y": 0.0},
        "scale": {"x": 1.0, "y": 1.0}, "scale_rel": {"x": 1.0, "y": 1.0},
        "bounds": {"x": 0.0, "y": 0.0}, "bounds_rel": {"x": 0.0, "y": 0.0},
        "scale_filter": "bicubic", "blend_method": "default", "blend_type": "normal",
        "show_transition": {"duration": 0}, "hide_transition": {"duration": 0},
        "private_settings": {},
    }


def common(name, uid, sid):
    return {
        "prev_ver": 503319296, "name": name, "uuid": uid, "id": sid, "versioned_id": sid,
        "settings": {}, "mixers": 0, "sync": 0, "flags": 0, "volume": 1.0, "balance": 0.5,
        "enabled": True, "muted": False, "hotkeys": {}, "deinterlace_mode": 0,
        "deinterlace_field_order": 0, "monitoring_type": 0, "monitoring_enabled": False,
        "private_settings": {},
    }


def main():
    out = sys.argv[1]
    args = sys.argv[2:]
    audio = "--audio" in args
    method = 0
    if "--method" in args:
        method = {"auto": 0, "wgc": 1, "bitblt": 2}[args[args.index("--method") + 1].lower()]

    src_uuid = str(uuid.uuid4())
    scene_uuid = str(uuid.uuid4())

    scene = common("AWC 测试场景", scene_uuid, "scene")
    scene["settings"] = {"custom_size": False, "id_counter": 1,
                         "items": [item("AWC Test", src_uuid, 1)]}
    scene["canvas_uuid"] = ""

    src = common("AWC Test", src_uuid, "awc_window_capture")
    src["settings"] = {
        "match_exe": "",
        "match_class": "Qt5158QWindowToolSaveBits",
        "match_title": "UIPlatform",
        "method": method, "priority": 0,
        "cursor": True, "client_area": True, "force_sdr": False,
        "compatibility": False, "allow_tool_window": True,
        "capture_audio": audio,
    }
    if audio:
        src["mixers"] = 255
        src["volume"] = 1.0

    coll_name = os.path.splitext(os.path.basename(out))[0]
    coll = {
        "name": coll_name, "version": 2, "canvases": [], "groups": [],
        "sources": [scene, src],
        "scene_order": [{"name": "AWC 测试场景"}],
        "current_scene": "AWC 测试场景", "current_program_scene": "AWC 测试场景",
        "current_transition": "Cut", "transition_duration": 300,
        "transitions": [], "quick_transitions": [], "saved_projectors": [],
        "preview_locked": False, "scaling_enabled": False,
        "virtual-camera": {"type2": 0}, "modules": {},
        "resolution": {"x": 1920, "y": 1080},
    }

    with open(out, "w", encoding="utf-8") as f:
        json.dump(coll, f, ensure_ascii=False, indent=2)
    print("已生成:", out, "audio =", audio, "method =", method)


if __name__ == "__main__":
    main()
