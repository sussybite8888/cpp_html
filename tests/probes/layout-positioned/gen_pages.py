#!/usr/bin/env python3
"""Writes the probe pages of layout-positioned. Each case is one positioned container in a page, so that a difference
from Chrome names the case by its path. Expectations come from Chrome only (see positioned_test.cpp):

  node tools/chrome/chrome_ref.mjs <page>.html --layout /tmp/ref.json --no-style
  tests/probes/layout-inline-lines/extract_expected.py /tmp/ref.json > <page>.expected.json
"""
import html
import os

HEAD = """<!doctype html><html><meta charset=utf-8><style>
body{margin:0;font:16px/20px Helvetica}
.c{position:relative;width:200px;height:100px;margin:4px 0 4px 4px;outline:1px solid #ccc}
.k{display:block;width:40px;height:10px;background:#9bd}
.w{display:block;width:90px;height:10px;background:#9bd}
.q{position:absolute;background:#f88;min-width:1px;min-height:1px}
.a{position:absolute;anchor-name:--a;left:60px;top:40px;width:30px;height:20px;background:#8c8}
%s
</style><body>
"""

K = '<b class=k></b>'


def page(name, extra, cases):
    body = []
    for c in cases:
        body.append(c)
    with open(name + ".html", "w") as f:
        # One line: these are data, in the generator's terms. A difference names its case by path, not by line.
        f.write(HEAD % extra.replace("\n", "") + "".join(body) + "\n")


def box(q, inner=K, cstyle="", before="", after=""):
    return f'<div class=c style="{cstyle}">{before}<div class=q style="{q}">{inner}</div>{after}</div>'


def anchored(q, inner=K, cstyle="", astyle="", extra=""):
    return f'<div class=c style="{cstyle}"><div class=a style="{astyle}"></div>{extra}<div class=q style="{q}">{inner}</div></div>'


# --- insets, margins, sizes ------------------------------------------------------------------------------------------
cases = []
for q in ["left:10px;top:10px", "right:10px;bottom:10px", "left:10px;right:10px", "top:10px;bottom:10px",
          "left:10px;right:10px;top:10px;bottom:10px", "inset:10%", "left:10px;right:10px;width:50px",
          "top:10px;bottom:10px;height:30px", "left:10px;right:10px;width:50px;margin-left:auto",
          "left:10px;right:10px;width:50px;margin-right:auto", "left:10px;right:10px;width:50px;margin:0 auto",
          "top:10px;bottom:10px;height:30px;margin:auto 0", "top:10px;bottom:10px;height:30px;margin-top:auto",
          "left:10px;right:10px;width:300px;margin:0 auto", "top:10px;bottom:10px;height:300px;margin:auto 0",
          "left:10px;width:50px;margin:0 auto", "right:10px;width:50px;margin:0 auto",
          "left:10px;right:10px;margin:0 auto", "left:10px;right:10px;margin:5px 6px 7px 8px",
          "left:10%;top:10%;width:20%;height:20%", "left:10%;top:10%;margin:5%;padding:5%;width:20%;height:20%",
          "left:0;right:0;width:50px;min-width:80px", "left:0;right:0;max-width:80px",
          "top:0;bottom:0;max-height:30px", "top:0;bottom:0;min-height:150px",
          "left:0;right:0;box-sizing:border-box;padding:0 10px;border:0 solid;border-left-width:3px",
          "left:0;right:0;top:0;bottom:0;aspect-ratio:1", "left:0;top:0;bottom:0;aspect-ratio:1",
          "left:0;right:0;top:0;aspect-ratio:2", "left:0;right:0;top:0;bottom:0;width:50px;aspect-ratio:1",
          "left:0;top:0;width:50px;aspect-ratio:2", "left:0;top:0;height:50px;aspect-ratio:2",
          "left:0;right:0;top:0;bottom:0;height:50px;aspect-ratio:2",
          "left:0;width:max-content", "left:0;width:min-content", "left:0;width:fit-content", "left:0;right:0;width:fit-content",
          "left:0;right:0;width:stretch", "left:10px;width:stretch;margin-right:20px", "top:10px;height:stretch;margin-bottom:20px",
          "right:0;width:stretch", "left:-10px;right:-20px;top:-5px;bottom:-5px", "left:150px;right:150px", "top:80px;bottom:80px",
          "left:150px;right:150px;padding:0 3px", "left:calc(10px + 5%);top:calc(50% - 10px)"]:
    cases.append(box(q))
for q in ["left:10px;right:10px;width:50px", "left:10px;right:10px;width:300px;margin:0 auto", "right:10px", "left:10px",
          "left:10px;right:10px;width:50px;margin-left:auto"]:
    cases.append(box(q, cstyle="direction:rtl"))
    cases.append(box(q + ";direction:rtl"))
for q in ["left:0;top:0", "right:0;bottom:0", "left:0;right:0;top:0;bottom:0"]:
    cases.append(box(q, cstyle="border:7px solid;padding:9px"))
cases.append('<div class=c style="position:static;margin-top:50px"><div class=q style="left:0;top:0"></div></div>')
page("insets", "", cases)

# --- static positions --------------------------------------------------------------------------------------------------
cases = []
K2 = '<b class=k></b>'
for q in ["", "left:10px", "right:10px", "top:10px", "bottom:10px", "width:50px", "left:0;right:auto"]:
    cases.append(box(q, before=K2, after=K2))
    cases.append(box(q, cstyle="padding:6px 8px", before="", after=K2))
    cases.append(f'<div class=c>text <span class=q style="{q}">{K2}</span> more</div>')
    cases.append(box(q, cstyle="direction:rtl", before=K2, after=K2))
    cases.append(f'<div class=c style="direction:rtl">text <span class=q style="{q}">{K2}</span> more</div>')
    cases.append(box(q + ";direction:rtl", before=K2, after=K2))
    cases.append(box(q + ";direction:ltr", cstyle="direction:rtl", before=K2, after=K2))
for q in ["", "width:50px"]:
    # Below a static parent the candidate travels up to the containing block.
    cases.append(f'<div class=c><div style="margin:5px;padding:3px">{K2}<div class=q style="{q}">{K2}</div></div></div>')
    cases.append(f'<div class=c><div style="margin:5px;padding:3px;direction:rtl">{K2}<div class=q style="{q}">{K2}</div></div></div>')
    cases.append(f'<div class=c><div style="writing-mode:vertical-rl;height:60px;width:80px;margin-left:10px">{K2}<div class=q style="{q}">{K2}</div></div></div>')
    cases.append(f'<div class=c style="writing-mode:vertical-rl">{K2}<div class=q style="{q}">{K2}</div></div>')
    cases.append(f'<div class=c style="writing-mode:vertical-lr">{K2}<div class=q style="{q}">{K2}</div></div>')
    cases.append(f'<div class=c style="text-align:center">text<span class=q style="{q}">{K2}</span></div>')
    cases.append(f'<div class=c style="text-align:right">text<div class=q style="{q}">{K2}</div></div>')
for q in ["", "justify-self:end;align-self:end", "justify-self:center;align-self:center", "justify-self:stretch;align-self:start"]:
    # An explicit alignment goes by the static-position rectangle.
    cases.append(box(q, cstyle="padding:10px 20px 30px 40px;box-sizing:border-box", before=K2))
    cases.append(f'<div class=c><div style="margin:5px;padding:3px;width:100px">{K2}<div class=q style="{q}">{K2}</div></div></div>')
    cases.append(f'<div class=c><div style="margin:5px;padding:3px;width:100px;direction:rtl">{K2}<div class=q style="{q}">{K2}</div></div></div>')
    cases.append(f'<div class=c>text <span class=q style="{q}">{K2}</span> more</div>')
    cases.append(f'<div class=c>{K2}<div class=q style="margin:7px 3px 5px 9px;{q}">{K2}</div></div>')
    cases.append(f'<div class=c><div style="margin:5px;padding:3px;width:100px">{K2}<div class=q style="width:120px;{q}">{K2}</div></div></div>')
LONG = "word " * 40
for q in ["", "left:50px", "right:50px", "left:50px;right:10px", "justify-self:center", "justify-self:end"]:
    # What an auto size fits: from the static position to the far side of the containing block.
    cases.append(f'<div class=c style="padding-left:30px;width:170px"><div class=q style="{q}">{LONG}</div></div>')
    cases.append(f'<div class=c><div style="margin-left:30px;width:50px"><div class=q style="{q}">{LONG}</div></div></div>')
    cases.append(f'<div class=c style="direction:rtl"><div style="margin-right:30px;width:50px"><div class=q style="{q}">{LONG}</div></div></div>')
    cases.append(f'<div class=c>text <span class=q style="{q}">{LONG}</span></div>')
page("static", "", cases)

# The static position in flex and grid containers (layout-flex, layout-grid).
cases = []
for q in ["", "width:50px", "align-self:end;justify-self:center"]:
    cases.append(f'<div class=c style="display:flex;justify-content:center;align-items:center">{K2}<div class=q style="{q}">{K2}</div></div>')
    cases.append(f'<div class=c style="display:flex;justify-content:flex-end;align-items:flex-end">{K2}<div class=q style="{q}">{K2}</div></div>')
    cases.append(f'<div class=c style="display:grid;">{K2}<div class=q style="{q}">{K2}</div></div>')
A = 'anchor-name:--b;width:10px;height:10px;background:#8c8'
cases.append(f'<div class=c style="display:flex"><div style="flex:1"></div><div style="{A}"></div><div class=q style="left:anchor(--b right);top:anchor(--b bottom)"></div></div>')
page("static-flex-grid", "", cases)

# --- alignment ---------------------------------------------------------------------------------------------------------
cases = []
for v in ["start", "end", "center", "stretch", "normal", "self-start", "self-end", "flex-start", "flex-end", "left", "right",
          "safe end", "unsafe end", "safe center", "baseline", "anchor-center"]:
    for q in ["left:10px;right:10px;justify-self:%s", "left:10px;right:10px;width:50px;justify-self:%s",
              "left:10px;right:10px;width:300px;justify-self:%s", "left:10px;justify-self:%s", "right:10px;justify-self:%s",
              "justify-self:%s", "top:10px;bottom:10px;align-self:%s", "top:10px;bottom:10px;height:30px;align-self:%s",
              "top:10px;bottom:10px;height:300px;align-self:%s", "top:10px;align-self:%s", "bottom:10px;align-self:%s", "align-self:%s"]:
        cases.append(box(q % v))
for q in ["left:10px;right:10px;width:50px;justify-self:start", "left:10px;right:10px;width:50px;justify-self:end",
          "left:10px;right:10px;width:50px;justify-self:self-start", "left:10px;right:10px;width:50px;justify-self:self-end",
          "left:10px;right:10px;width:50px;justify-self:left", "top:10px;bottom:10px;height:30px;align-self:self-end"]:
    for cs, s in [("direction:rtl", ""), ("", "direction:rtl"), ("writing-mode:vertical-rl", ""), ("", "writing-mode:vertical-rl"),
                  ("writing-mode:vertical-lr;direction:rtl", "")]:
        cases.append(box(q + ";" + s, cstyle=cs))
for q in ["left:10px;right:10px;width:50px;justify-self:end;margin:0 3px 0 7px", "left:10px;right:10px;width:50px;justify-self:center;margin:0 3px 0 7px",
          "left:10px;right:10px;width:50px;justify-self:end;margin:0 auto", "left:10px;right:10px;width:50px;justify-self:center;margin-left:auto",
          "left:170px;right:10px;width:50px;justify-self:center", "left:170px;right:10px;width:50px;justify-self:end",
          "left:-30px;right:210px;width:50px;justify-self:center", "left:150px;right:150px;width:50px;justify-self:end", "left:150px;right:150px;width:50px;justify-self:center",
          "left:150px;right:150px;width:50px;justify-self:safe end", "left:150px;right:150px;width:50px;justify-self:unsafe center"]:
    cases.append(box(q))
page("alignment", "", cases)

# --- writing modes -------------------------------------------------------------------------------------------------------
cases = []
for wm in ["writing-mode:vertical-rl", "writing-mode:vertical-lr", "writing-mode:vertical-rl;direction:rtl", "writing-mode:vertical-lr;direction:rtl",
           "writing-mode:sideways-rl", "writing-mode:sideways-lr", "direction:rtl"]:
    for q in ["left:10px;top:10px", "right:10px;bottom:10px", "left:10px;right:10px", "top:10px;bottom:10px", "inset:5px", "",
              "left:10px;right:10px;width:50px", "top:10px;bottom:10px;height:30px", "left:10%;top:10%;margin:5%;padding:5%;width:20%;height:20%",
              "left:10px;right:10px;width:50px;margin:0 auto", "top:10px;bottom:10px;height:30px;margin:auto 0"]:
        cases.append(box(q, cstyle=wm))
        cases.append(box(q + ";" + wm))
        cases.append(box(q, cstyle=wm, inner='<b class=k></b><b class=k></b>'))
page("writing-modes", "", cases)

# --- replaced ------------------------------------------------------------------------------------------------------------
cases = []
IMG = '<img class=q src="data:image/gif;base64,R0lGODlhAQABAAAAACH5BAEKAAEALAAAAAABAAEAAAICTAEAOw==" style="%s">'
for q in ["left:0;top:0", "left:10px;right:10px", "left:10px;right:10px;top:10px;bottom:10px", "right:0;bottom:0", "width:50px", "height:50px",
          "left:10px;right:10px;margin:0 auto;width:50px", "left:10px;right:10px;justify-self:stretch", "top:10px;bottom:10px;align-self:stretch",
          "left:10px;right:10px;justify-self:center", "left:10px;right:10px;justify-self:end", "left:10%;top:10%;width:50%;height:50%",
          "left:0;top:0;max-width:0", "left:0;top:0;min-width:30px", "left:0;right:0;width:stretch", "left:0;right:0;top:0;bottom:0;width:50px"]:
    cases.append('<div class=c>' + IMG % q + '</div>')
    cases.append(f'<div class=c><canvas class=q style="{q}"></canvas></div>')
page("replaced", "", cases)

# --- containing blocks -----------------------------------------------------------------------------------------------------
cases = []
for t in ["transform:translate(10px,5px)", "filter:blur(0)", "will-change:transform", "contain:paint", "contain:layout", "perspective:10px", "backdrop-filter:blur(0)", "translate:5px", ""]:
    cases.append(f'<div class=c style="position:static"><div style="margin:7px;width:100px;height:50px;{t}"><div class=q style="position:fixed;left:3px;top:4px">{K}</div><div class=q style="left:3px;top:4px">{K}</div></div></div>')
SP = 'position:relative;background:#eee'
for q in ["left:0;top:0", "right:0;bottom:0", "left:0;right:0", "top:0;bottom:0", "inset:0", "", "left:50%;top:50%;width:50%;height:50%"]:
    Q = f'<b class=q style="{q}">{K}</b>'
    cases.append(f'<div class=c>before <span style="{SP}">in{Q}side</span> after</div>')
    cases.append(f'<div class=c>before <span style="{SP};padding:2px 5px;border:3px solid">in{Q}side</span> after</div>')
    cases.append(f'<div class=c>before <span style="{SP};padding:2px 5px;border:3px solid">in{Q}side the very long inline box that wraps over a few lines and ends</span> after</div>')
    cases.append(f'<div class=c>before <span style="{SP};padding:2px 5px;border:3px solid">some long text here to break it onto the next line{Q}</span> after</div>')
    cases.append(f'<div class=c style="direction:rtl">before <span style="{SP};padding:2px 5px;border:3px solid">in{Q}side the very long inline box that wraps over a few lines and ends</span> after</div>')
    cases.append(f'<div class=c style="writing-mode:vertical-rl">before <span style="{SP};padding:2px 5px;border:3px solid">in{Q}side the long inline box that wraps over a few lines</span> after</div>')
    cases.append(f'<div class=c>before <span style="{SP}"><span>nested{Q} a</span></span> after</div>')
    cases.append(f'<div class=c>before <span style="{SP}">x<div>block{Q}</div>y</span> after</div>')
    cases.append(f'<div class=c>before <span style="{SP}">x<div style="position:static"><div style="height:5px"></div>{Q}</div>y</span> after</div>')
    cases.append(f'<div class=c>before <span style="position:relative;left:10px;top:5px">in{Q}side</span> after</div>')
    cases.append(f'<div class=c style="overflow:auto;width:100px;height:60px">{K}<b class=q style="{q}">{K}</b><div style="height:300px;width:300px"></div></div>')
    cases.append(f'<div class=c style="overflow:hidden;width:100px;height:60px;border:3px solid;padding:5px">{K}<b class=q style="{q}">{K}</b></div>')
page("containing-blocks", "", cases)

# --- anchor() and anchor-size() ---------------------------------------------------------------------------------------------
cases = []
for s in ["left", "right", "top", "bottom", "center", "start", "end", "self-start", "self-end", "inside", "outside", "25%", "calc(25% + 5%)"]:
    for prop in ["left", "right", "top", "bottom"]:
        cases.append(anchored(f"position-anchor:--a;{prop}:anchor({s})"))
        cases.append(anchored(f"{prop}:anchor(--a {s})", cstyle="direction:rtl"))
        cases.append(anchored(f"{prop}:anchor({s} --a);writing-mode:vertical-rl", cstyle="writing-mode:vertical-lr"))
for q in ["left:anchor(--a right,7px)", "left:anchor(--nope right,7px)", "left:anchor(--nope right)", "left:calc(anchor(--a right) + 5px);top:calc(anchor(--a bottom) * 2)",
          "left:calc(anchor(--nope right) + 5px);top:3px", "left:anchor(--a top);top:3px", "left:anchor(--a top,9px);top:3px",
          "left:anchor(--nope right,anchor(--a left))", "left:anchor(--a right,10%)", "left:min(anchor(--a right),5px)", "left:anchor(right)", "left:anchor(right,12px)",
          "position-anchor:--nope;left:anchor(right,12px)", "position-anchor:none;left:anchor(right,12px)", "position-anchor:--a;left:anchor(--nope right,12px)",
          "left:anchor(--a right);right:anchor(--a left)", "left:anchor(--a left);right:anchor(--a right)", "left:anchor(--a left);right:anchor(--a right);top:anchor(--a top);bottom:anchor(--a bottom)",
          "width:anchor-size(--a width)", "height:anchor-size(--a height)", "width:anchor-size(--a height);height:anchor-size(--a width)",
          "position-anchor:--a;width:anchor-size();height:anchor-size()", "position-anchor:--a;width:anchor-size(height)", "width:anchor-size(--a block);height:anchor-size(--a inline)",
          "width:anchor-size(--a self-block);height:anchor-size(--a self-inline);writing-mode:vertical-rl", "width:anchor-size(--nope width)", "width:anchor-size(--nope width,33px)",
          "width:calc(anchor-size(--a width) * 2 + 1px)", "width:calc(anchor-size(--nope width) * 2)", "min-width:anchor-size(--a width);max-height:anchor-size(--a height)",
          "left:anchor-size(--a width)", "top:calc(anchor-size(--a height) + 5px)", "margin-left:anchor-size(--a width)", "margin:anchor-size(--a height)", "padding-left:10px;width:anchor-size(--a width);box-sizing:border-box",
          "max-width:anchor-size(--nope width,5px)", "max-width:anchor-size(--nope width)", "margin-left:anchor-size(--nope width)", "left:0;right:0;width:anchor-size(--nope width)"]:
    cases.append(anchored(q))
# Which anchor: tree order, out of flow, anchor-scope, nesting, inline anchors, scrollers.
A = 'anchor-name:--b;width:10px;height:10px;background:#8c8'
cases.append(f'<div class=c><div style="{A}"></div><div style="{A};margin-left:30px"></div><div class=q style="left:anchor(--b right);top:anchor(--b top)"></div></div>')
cases.append(f'<div class=c><div class=q style="left:anchor(--b right);top:anchor(--b top)"></div><div style="{A}"></div></div>')
cases.append(f'<div class=c><div style="{A}"></div><div class=q style="left:anchor(--b right);top:anchor(--b top)"></div><div style="{A};margin-left:30px"></div></div>')
cases.append(f'<div class=c><div style="{A};position:absolute;left:50px;top:20px"></div><div class=q style="left:anchor(--b right);top:anchor(--b top)"></div></div>')
cases.append(f'<div class=c><div class=q style="left:anchor(--b right,1px);top:anchor(--b top,1px)"></div><div style="{A};position:absolute;left:50px;top:20px"></div></div>')
cases.append(f'<div class=c><div style="{A}"></div><div style="{A};margin-left:30px;position:absolute;left:50px;top:20px"></div><div class=q style="left:anchor(--b right);top:anchor(--b top)"></div></div>')
cases.append(f'<div class=c><div style="{A}"></div><div class=q style="left:anchor(--b right);top:anchor(--b top)"></div><div style="{A};margin-left:30px;position:absolute;left:50px;top:20px"></div></div>')
cases.append(f'<div class=c><div style="margin:10px;padding:5px"><div style="{A}"></div></div><div class=q style="left:anchor(--b right);top:anchor(--b top)"></div></div>')
cases.append(f'<div class=c><div style="margin:10px;position:relative;left:5px;top:6px"><div style="{A}"></div></div><div class=q style="left:anchor(--b right);top:anchor(--b top)"></div></div>')
cases.append(f'<div class=c><div style="margin:10px;position:relative"><div style="{A}"></div></div><div style="position:relative;margin:7px"><div class=q style="left:anchor(--b right,1px);top:anchor(--b top,1px)"></div></div></div>')
cases.append(f'<div class=c><div style="margin:10px;position:relative"><div style="{A}"><div class=q style="left:anchor(--b right,1px);top:anchor(--b top,1px)"></div></div></div></div>')
cases.append(f'<div class=c><div style="margin:10px;anchor-scope:--b"><div style="{A}"></div></div><div class=q style="left:anchor(--b right,1px);top:anchor(--b top,1px)"></div></div>')
cases.append(f'<div class=c><div style="margin:10px;anchor-scope:all"><div style="{A}"></div></div><div class=q style="left:anchor(--b right,1px);top:anchor(--b top,1px)"></div></div>')
cases.append(f'<div class=c><div style="position:relative;margin:10px;anchor-scope:--b"><div style="{A}"></div><div class=q style="left:anchor(--b right,1px);top:anchor(--b top,1px)"></div></div></div>')
cases.append(f'<div class=c><div style="position:relative;margin:10px;anchor-scope:--c"><div style="{A}"></div></div><div class=q style="left:anchor(--b right,1px);top:anchor(--b top,1px)"></div></div>')
cases.append(f'<div class=c><div style="{A};anchor-scope:--b"></div><div class=q style="left:anchor(--b right,1px);top:anchor(--b top,1px)"></div></div>')
cases.append(f'<div class=c><span style="anchor-name:--b">anchor</span><div class=q style="left:anchor(--b right);top:anchor(--b bottom)"></div></div>')
cases.append(f'<div class=c>some text <span style="anchor-name:--b;padding:2px;border:1px solid">anchor over the lines of a block that wraps</span><div class=q style="left:anchor(--b right);top:anchor(--b bottom);right:anchor(--b left);bottom:anchor(--b top)"></div></div>')
cases.append(f'<div class=c style="anchor-name:--b;"><div class=q style="left:anchor(--b right,1px);top:anchor(--b bottom,1px)"></div></div>')
cases.append(f'<div class=c style="position:static"><div style="{A};margin:10px;transform:translate(20px,20px)"></div><div class=q style="position:fixed;left:anchor(--b right,1px);top:anchor(--b bottom,1px)"></div></div>')
cases.append(f'<div class=c style="border:5px solid;padding:7px"><div style="{A}"></div><div class=q style="left:anchor(--b right);top:anchor(--b bottom);right:anchor(--b left);bottom:anchor(--b top)"></div></div>')
cases.append(f'<div class=c style="overflow:hidden;width:100px;height:60px"><div style="height:30px"></div><div style="{A}"></div><div style="height:300px"></div><div class=q style="left:anchor(--b right);top:anchor(--b bottom)"></div></div>')
cases.append(f'<div class=c><div id=sc style="overflow:hidden;width:100px;height:60px;border:2px solid"><div style="height:30px"></div><div style="{A}"></div><div style="height:300px"></div></div><div class=q style="left:anchor(--b right);top:anchor(--b bottom)"></div></div>')
for wm in ["direction:rtl", "writing-mode:vertical-rl", "writing-mode:vertical-lr;direction:rtl"]:
    cases.append(f'<div class=c style="{wm}"><div style="{A}"></div><div class=q style="left:anchor(--b right);top:anchor(--b bottom);right:anchor(--b left);bottom:anchor(--b top)"></div></div>')
    cases.append(f'<div class=c style="{wm}"><div style="{A}"></div><div class=q style="left:anchor(--b start);top:anchor(--b end);width:anchor-size(--b inline);height:anchor-size(--b block)"></div></div>')
page("anchor-functions", "", cases)

# --- position-area -------------------------------------------------------------------------------------------------------------
cases = []
AREAS = ["top", "bottom", "left", "right", "center", "start", "end", "span-all", "top left", "top right", "bottom left", "bottom right",
         "top center", "center left", "center center", "span-top", "span-bottom", "span-left", "span-right", "top span-left", "top span-right", "bottom span-all", "span-all left",
         "block-start", "block-end", "inline-start", "inline-end", "block-start inline-end", "self-block-start", "self-inline-end", "self-start", "self-end", "x-start", "y-end", "x-self-start",
         "start end", "end start", "span-start", "span-end", "span-start end", "start span-end", "span-block-start", "span-inline-end", "none"]
for ar in AREAS:
    cases.append(anchored(f"position-anchor:--a;position-area:{ar}"))
    cases.append(anchored(f"position-anchor:--a;position-area:{ar}", inner=''))
for ar in ["top", "bottom left", "center", "span-all", "span-left", "start", "self-start"]:
    for q in ["width:100%", "height:100%;width:50%", "left:3px;top:3px", "right:3px;bottom:3px", "left:3px;right:3px;top:3px;bottom:3px", "margin:3px", "margin:auto",
              "justify-self:start;align-self:start", "justify-self:end;align-self:end", "justify-self:center;align-self:center", "justify-self:stretch;align-self:stretch", "justify-self:anchor-center;align-self:anchor-center",
              "width:150px;height:150px", "direction:rtl", "writing-mode:vertical-rl", "padding:3px;border:1px solid"]:
        cases.append(anchored(f"position-anchor:--a;position-area:{ar};{q}"))
    cases.append(anchored(f"position-anchor:--a;position-area:{ar}", cstyle="direction:rtl"))
    cases.append(anchored(f"position-anchor:--a;position-area:{ar}", cstyle="writing-mode:vertical-rl"))
    cases.append(anchored(f"position-anchor:--nope;position-area:{ar}"))
    cases.append(anchored(f"position-area:{ar}"))
    cases.append(anchored(f"position-anchor:--a;position-area:{ar}", astyle="left:-40px;top:-50px"))
    cases.append(anchored(f"position-anchor:--a;position-area:{ar}", astyle="left:300px;top:150px"))
for q in ["left:anchor(right)", "justify-self:anchor-center", "align-self:anchor-center", "justify-self:anchor-center;align-self:anchor-center;top:anchor(bottom)", "justify-self:anchor-center;left:0;right:0", "justify-self:anchor-center;left:10px", "justify-self:anchor-center;width:300px", "justify-self:anchor-center;width:150px",
          "align-self:anchor-center;left:anchor(right)", "justify-self:anchor-center;bottom:anchor(top)"]:
    cases.append(anchored(f"position-anchor:--a;{q}"))
    cases.append(anchored(q))
page("position-area", "", cases)

# --- fallbacks ------------------------------------------------------------------------------------------------------------------
TRY = """
@position-try --above{bottom:anchor(--a top);top:auto}
@position-try --right{left:anchor(--a right);top:anchor(--a top)}
@position-try --small{left:anchor(--a right);width:10px;height:10px;top:0}
@position-try --area{position-area:top right}
@position-try --margin{margin:3px;top:anchor(--a bottom)}
@position-try --bad{left:anchor(--nope right);top:0}
.b{left:anchor(--a right);top:anchor(--a bottom);width:60px;height:30px;position-anchor:--a}
.small{left:anchor(--a right);top:anchor(--a bottom);width:30px;height:15px;position-anchor:--a}
"""
cases = []
rules = []
def fb(q, astyle="", cstyle="", extra=""):
    # In rules, not in style attributes: @position-try declarations sit above the author's normal ones (see positioned_test.cpp).
    rules.append(f".t{len(rules)}{{{q}}}")
    return f'<div class=c style="{cstyle}"><div class=a style="{astyle}"></div>{extra}<div class="q b t{len(rules) - 1}"></div></div>'
LOW = "left:60px;top:85px"
RIGHT = "left:150px;top:40px"
CORNER = "left:150px;top:85px"
for opts in ["none", "--above", "--right", "--small", "--area", "--margin", "--bad", "--bad,--above", "flip-block", "flip-inline", "flip-block flip-inline", "flip-start", "flip-x", "flip-y", "flip-start flip-block", "flip-block flip-start", "flip-x flip-start", "--above flip-inline", "flip-inline --above", "top", "bottom right", "top left", "span-top left", "--nope", "--nope,--above", "flip-block,flip-inline", "flip-inline,flip-block"]:
    for a in ["", LOW, RIGHT, CORNER]:
        cases.append(fb(f"position-try-fallbacks:{opts}", astyle=a))
    cases.append(fb(f"position-try-fallbacks:{opts};position-area:bottom right;left:auto;top:auto", astyle=CORNER))
    cases.append(fb(f"position-try-fallbacks:{opts};position-area:bottom;left:auto;top:auto;justify-self:start;align-self:end", astyle=LOW))
    cases.append(fb(f"position-try-fallbacks:{opts};margin:1px 2px 3px 4px;justify-self:start;align-self:end;top:anchor(--a bottom);bottom:0", astyle=LOW))
    cases.append(fb(f"position-try-fallbacks:{opts}", astyle=CORNER, cstyle="writing-mode:vertical-rl"))
    cases.append(fb(f"position-try-fallbacks:{opts};writing-mode:vertical-rl", astyle=CORNER))
    cases.append(fb(f"position-try-fallbacks:{opts};direction:rtl", astyle=CORNER))
for order in ["normal", "most-width", "most-height", "most-block-size", "most-inline-size"]:
    for opts in ["--above,--right", "top,left,right,bottom", "flip-block,flip-inline", "top left,bottom right,top right,bottom left"]:
        for a in ["", "left:150px;top:10px", "left:10px;top:85px", "left:110px;top:60px"]:
            cases.append(fb(f"position-try-order:{order};position-try-fallbacks:{opts};position-area:bottom right;left:auto;top:auto;width:20px;height:10px", astyle=a))
            cases.append(fb(f"position-try-order:{order};position-try-fallbacks:{opts};position-area:bottom right;left:auto;top:auto;width:20px;height:10px;writing-mode:vertical-rl", astyle=a))
# What counts as overflow.
for q in ["left:190px;top:0;width:20px;position-try-fallbacks:--above", "top:90px;left:0;height:20px;position-try-fallbacks:--above",
          "left:0;right:0;width:300px;position-try-fallbacks:--above", "left:-5px;top:0;position-try-fallbacks:--above",
          "right:-5px;left:auto;top:0;position-try-fallbacks:--above", "left:auto;top:auto;position-try-fallbacks:--above",
          "margin-left:150px;left:0;top:0;position-try-fallbacks:--above", "left:0;top:0;right:150px;position-try-fallbacks:--above",
          "left:anchor(--a right);right:anchor(--a left);position-try-fallbacks:--above"]:
    cases.append(fb(q))
# Scrollable containing block and a scroller around the anchor.
cases.append(fb("position-try-fallbacks:--above", astyle=LOW, cstyle="overflow:auto"))
cases.append(fb("position-try-fallbacks:--above", astyle=LOW, cstyle="overflow:auto", extra='<div style="height:400px"></div>'))
cases.append(fb("position-try-fallbacks:--above", astyle="left:60px;top:300px", cstyle="overflow:auto", extra='<div style="height:400px"></div>'))
cases.append(fb("left:-5px;top:0;position-try-fallbacks:--above", cstyle="overflow:auto"))
cases.append(fb("position-try-fallbacks:--above", astyle=RIGHT, cstyle="overflow:auto"))
cases.append(fb("position-try-fallbacks:--above", astyle=RIGHT, cstyle="overflow:auto;direction:rtl"))
cases.append(fb("left:auto;right:anchor(--a left);top:0;position-try-fallbacks:--above", astyle="left:10px;top:40px", cstyle="overflow:auto;direction:rtl"))
cases.append(fb("left:0;top:0;width:300px;right:0;justify-self:end", cstyle="overflow:auto"))
cases.append(fb("left:0;top:0;width:300px;right:0;justify-self:center", cstyle="overflow:auto"))
cases.append(fb("left:auto;top:auto;width:300px;position-area:left", cstyle="overflow:auto"))
cases.append(fb("left:auto;top:auto;width:300px;position-area:right", cstyle="overflow:auto"))
cases.append(fb("left:auto;top:auto;height:300px;position-area:top", cstyle="overflow:auto"))
cases.append(fb("position-try-fallbacks:--above;position:fixed", astyle=LOW, cstyle="overflow:auto;transform:scale(1)"))
# Tactics against the writing modes of the box and of its containing block, with room for most results.
for cw in ["", "writing-mode:vertical-rl", "direction:rtl", "writing-mode:vertical-lr;direction:rtl"]:
    for sw in ["", "writing-mode:vertical-rl", "direction:rtl"]:
        for t in ["flip-block", "flip-inline", "flip-start", "flip-x", "flip-y", "flip-start flip-block", "flip-block flip-start",
                  "flip-start flip-inline", "flip-inline flip-start", "flip-block flip-inline", "flip-x flip-start"]:
            cases.append(fb(f"left:anchor(--a right);top:anchor(--a bottom);width:30px;height:15px;position-try-fallbacks:{t};{sw}", astyle=CORNER, cstyle=cw))
            cases.append(fb(f"left:auto;top:auto;position-area:bottom right;width:30px;height:15px;position-try-fallbacks:{t};{sw}", astyle=CORNER, cstyle=cw))
            cases.append(fb(f"left:anchor(--a left);top:anchor(--a bottom);width:30px;height:15px;justify-self:end;margin:1px 2px 3px 4px;position-try-fallbacks:{t};{sw}", astyle=CORNER, cstyle=cw))
            cases.append(fb(f"left:anchor(--a 25%);top:anchor(--a start);width:anchor-size(--a width);height:anchor-size(--a height);max-height:30px;position-try-fallbacks:{t};{sw}", astyle=CORNER, cstyle=cw))
page("fallbacks", TRY + "".join(rules), cases)

# --- position-visibility and scrolled anchors (the page scrolls its scrollers with a script) ---------------------------------------
cases = []
SC = '<div class=sc style="overflow:hidden;width:100px;height:60px;%s"><div style="height:30px"></div><div class=t style="anchor-name:--s;width:10px;height:10px"></div><div style="height:300px;width:300px"></div></div>'
for scroll in ["", "left:0"]:
    for q in ["left:anchor(--s right);top:anchor(--s bottom);position-visibility:always", "left:anchor(--s right);top:anchor(--s bottom)", "position-anchor:--s;left:anchor(right);top:anchor(bottom)",
              "left:anchor(--s right);top:0", "position-anchor:--s;top:0;left:0", "position-anchor:--s;position-area:bottom right"]:
        cases.append(f'<div class=c>{SC % ""}<div class=q style="width:5px;height:5px;{q}"></div></div>')
        cases.append(f'<div class=c>{SC % "position:relative"}<div class=q style="width:5px;height:5px;{q}"></div></div>')
        cases.append(f'<div class=c style="overflow:hidden;">{SC % ""}<div class=q style="width:5px;height:5px;{q}"></div><div style="height:500px"></div></div>')
extra_js = """<script>for(const s of document.querySelectorAll('.sc')){s.scrollTop=20;s.scrollLeft=3}
for(const s of document.querySelectorAll('.c')){s.scrollTop=7}</script>"""
page("anchor-scroll", "", cases)
with open("anchor-scroll.html", "a") as f:
    f.write(extra_js)

# --- form controls, tables, flow roots ---------------------------------------------------------------------------------------
cases = []
for q in ["left:10px;right:10px", "left:10px;right:10px;top:10px;bottom:10px", "right:0;bottom:0", "left:0;width:50%"]:
    cases.append(f'<div class=c><table class=q style="{q}"><tr><td><b class=k></b></td></tr></table></div>')
    cases.append(f'<div class=c><div class=q style="display:flex;{q}">{K}</div></div>')
    cases.append(f'<div class=c><div class=q style="display:inline-block;{q}">{K}</div></div>')
    cases.append(f'<div class=c><ul class=q style="margin:0;padding:0;{q}"><li><b class=k></b></li></ul></div>')
    cases.append(f'<div class=c><div class=q style="overflow:auto;{q}"><div style="height:300px;width:300px"></div></div></div>')
    cases.append(f'<div class=c><div class=q style="float:left;{q}">{K}</div></div>')
    cases.append(f'<div class=c style="display:contents"><div class=q style="{q}">{K}</div></div>')
    cases.append(f'<div class=c><div class=q style="{q}"><div class=q style="right:0;bottom:0">{K}</div>{K}</div></div>')
    cases.append(f'<div class=c style="position:static"><div class=q style="{q}"><div style="height:10%;width:10%;background:#000"></div></div></div>')
    cases.append(f'<div class=c><div class=q style="{q}"><div style="height:50%;width:50%;background:#000">{K}</div><div style="position:absolute;height:50%;width:50%;background:#000"></div></div></div>')
# Percentages inside a stretched box and in one with an auto size.
page("misc", "", cases)

# Text sized by what it can have: a long string against each kind of range.
cases = []
LONG = "word " * 40
for q in ["position-area:top", "position-area:bottom right", "position-area:center", "position-area:span-all", "position-area:left", "position-area:span-right",
          "position-area:top;justify-self:start", "position-area:top;justify-self:stretch", "justify-self:anchor-center;top:anchor(bottom)", "align-self:anchor-center;left:anchor(right)",
          "justify-self:anchor-center;align-self:anchor-center", "left:anchor(right)", "right:anchor(left)", "left:anchor(right);top:anchor(bottom)", "bottom:anchor(top)",
          "left:anchor(left);right:anchor(right)", "left:anchor(right);max-width:50px", "position-area:top;max-height:15px", "position-area:top;overflow:auto", "position-area:top;width:max-content"]:
    cases.append(anchored(f"position-anchor:--a;{q}", inner=LONG))
page("anchor-sizing", "", cases)

# Implicit anchors: pseudo-elements (of popovers too, with a script: not here, the test page has no host for them). Absolute boxes of the root and with fixed.
page("implicit", """
.pa::before{content:"";position:absolute;width:5px;height:5px;left:anchor(right);top:anchor(bottom);background:#000;position-anchor:auto}
.pb::before{content:"";position:absolute;width:5px;height:5px;left:anchor(--pb right,1px);top:anchor(--pb bottom,1px);background:#000}
.pc::after{content:"";position:absolute;width:5px;height:5px;position-area:bottom right;position-anchor:--a;background:#000}
.pd::before{content:"";position:absolute;width:60px;height:30px;left:anchor(--a right);top:anchor(--a bottom);position-try-fallbacks:flip-block;background:#000}
.pe::before{content:"";position:absolute;width:5px;height:5px;left:anchor(right,3px);top:anchor(bottom,4px);background:#000}
.pf::before{content:"";position:absolute;width:5px;height:5px;position-area:bottom right;background:#000}
.pg::before{content:"";position:absolute;width:5px;height:5px;left:anchor(right,3px);top:anchor(bottom,4px);position-area:top left;background:#000}
.ph::before{content:"";position:absolute;width:5px;height:5px;position-anchor:none;position-area:bottom right;background:#000}
""", [
    '<div class=c><div class="pe" style="margin:20px;width:30px;height:30px"></div></div>',
    '<div class=c><div class="pf" style="margin:20px;width:30px;height:30px"></div></div>',
    '<div class=c><div class="pg" style="margin:20px;width:30px;height:30px"></div></div>',
    '<div class=c><div class="ph" style="margin:20px;width:30px;height:30px"></div></div>',
    '<div class=c><div class=a></div><div class="pb" style="anchor-name:--pb;margin:20px;width:30px;height:30px"></div></div>',
    '<div class=c><div class=a></div><div class="pa" style="margin:20px;width:30px;height:30px"></div></div>',
    '<div class=c><div class=a></div><div class="pc" style="margin:20px;width:30px;height:30px"></div></div>',
    '<div class=c><div class=a style="left:150px;top:85px"></div><div class="pd" style="margin:20px;width:30px;height:30px"></div></div>',
    '<div class=c><div class=a></div><div class=q style="position:fixed;left:anchor(--a right);top:anchor(--a bottom)"></div></div>',
    '<div class=c style="transform:scale(1)"><div class=a></div><div class=q style="position:fixed;left:anchor(--a right);top:anchor(--a bottom)"></div></div>',
    '<div class=c style="position:static"><div class=a></div><div class=q style="left:anchor(--a right);top:anchor(--a bottom)"></div></div>',
])

# Sticky boxes (the page scrolls its scrollers with a script; positioned_test.cpp does it through ScrollableArea).
cases = []
FILL = '<div style="height:600px;width:600px"></div>'
PRE = '<div style="height:50px"></div>'
S = 'width:50px;height:20px;background:#9bd;position:sticky'
SC = 'class=sc style="overflow:auto;width:150px;height:80px;position:relative;border:3px solid;%s"'
for q in ["top:0", "top:10px", "bottom:0", "bottom:10px", "left:0", "left:10px", "right:0", "top:10%", "top:0;bottom:0", "left:0;right:0", "top:-5px", "top:0;margin:5px", "top:0;left:0;right:5px;bottom:5px",
          "", "top:auto"]:
    cases.append(f'<div class=c><div {SC % ""}>{PRE}<div style="{S};{q}"></div>{FILL}</div></div>')
    cases.append(f'<div class=c><div {SC % "padding:7px"}>{PRE}<div style="{S};{q}"></div>{FILL}</div></div>')
    # Scrolled past the place where it sticks, with padding on the scroller.
    cases.append(f'<div class=c><div {SC % "padding:7px"}><div style="{S};{q}"></div>{FILL}</div></div>')
    # The containing block ends before the scrollport does.
    cases.append(f'<div class=c><div {SC % ""}><div style="height:60px;width:100px;padding:2px;margin:3px;background:#eee"><div style="{S};{q}"></div></div>{FILL}</div></div>')
    cases.append(f'<div class=c><div {SC % ""}><div style="height:500px;width:500px;margin:3px;padding:30px;background:#eee"><div style="{S};{q}"></div></div>{FILL}</div></div>')
    # In a table.
    cases.append(f'<div class=c><div {SC % ""}><table style="border-spacing:0;width:100px"><thead><tr><th style="{S};{q}"></th></tr></thead><tbody><tr><td style="height:500px"></td></tr></tbody></table>{FILL}</div></div>')
    # Sticky inside a relative box, an abspos box and through an overflow:hidden.
    cases.append(f'<div class=c><div {SC % ""}><div style="position:relative;top:7px;left:3px;height:300px"><div style="{S};{q}"></div></div>{FILL}</div></div>')
    cases.append(f'<div class=c><div {SC % ""}><div style="position:absolute;left:11px;top:13px;width:100px;height:300px"><div style="{S};{q}"></div></div>{FILL}</div></div>')
    cases.append(f'<div class=c style="overflow:hidden;height:60px"><div style="height:30px"></div><div style="{S};{q}"></div>{FILL}</div>')
    cases.append(f'<div class=c style="overflow:clip;height:60px"><div style="height:30px"></div><div style="{S};{q}"></div>{FILL}</div>')
for q in ["left:0", "right:0", "right:10px", "top:0"]:
    cases.append(f'<div class=c><div {SC % "direction:rtl"}>{PRE}<div style="{S};{q}"></div>{FILL}</div></div>')
    cases.append(f'<div class=c><div {SC % "writing-mode:vertical-rl"}><div style="width:100px;height:50px"></div><div style="{S};{q}"></div>{FILL}</div></div>')
    cases.append(f'<div class=c><div {SC % ""}><div style="display:inline-block;{S};{q}"></div>{FILL}</div></div>')
    cases.append(f'<div class=c><div {SC % ""}><div style="float:left;{S};{q}"></div>{FILL}</div></div>')
    cases.append(f'<div class=c style="padding:5px;width:300px;height:300px"><div style="height:9px"></div><div style="{S};{q}"></div></div>')
page("sticky", "", cases)
with open("sticky.html", "a") as f:
    f.write(extra_js)

# anchor-scope (CSS Anchor Positioning 1 §2.3): a lookup goes by the nearest scope around the box and the one around the anchor, which
# have to be one. The containing block is outside the scope in most of these: a component repeated in a list.
A = 'anchor-name:--b;width:10px;height:10px;background:#8c8'
AA = A + ';position:absolute;left:50px;top:20px'
Q = 'left:anchor(--b right,1px);top:anchor(--b top,2px)'
SCOPED = 'anchor-scope:--b;margin:3px;height:30px'
cases = []
def scoped(*parts):
    cases.append(f'<div class=c>{"".join(parts)}</div>')
q = f'<div class=q style="{Q}"></div>'
# The component: anchor and box in each of a repeated scope, the containing block around all of them.
scoped(f'<div style="{SCOPED}"><div style="{A}"></div>{q}</div>', f'<div style="{SCOPED}"><div style="{A};margin-left:20px"></div>{q}</div>')
scoped(f'<ul style="margin:0;padding:0;list-style:none"><li style="{SCOPED}"><span style="anchor-name:--b">x</span>{q}</li><li style="{SCOPED}"><span style="anchor-name:--b;margin-left:30px">y</span>{q}</li></ul>')
scoped(f'<div style="{SCOPED};anchor-scope:all"><div style="{A}"></div>{q}</div>')
scoped(f'<div style="{SCOPED};anchor-scope:--x,--b"><div><div style="{A}"></div></div><div>{q}</div></div>')
# An out-of-flow anchor in the scope, seen from outside it, and from inside.
scoped(f'<div style="{SCOPED}"><div style="{AA}"></div></div>{q}')
scoped(f'<div style="{SCOPED}"><div style="{AA}"></div>{q}</div>')
scoped(f'<div style="{SCOPED};anchor-scope:all"><div style="{AA}"></div></div>{q}')
# A box in a scope does not see the anchor of that name outside it.
scoped(f'<div style="{A}"></div><div style="{SCOPED}">{q}</div>')
scoped(f'<div style="{AA}"></div><div style="{SCOPED}">{q}</div>')
scoped(f'<div style="{A}"></div><div style="{SCOPED};anchor-scope:--x"><div class=q style="{Q}"></div></div>')
scoped(f'<div style="{A}"></div><div class=q style="{Q};anchor-scope:--b"></div>')
scoped(f'<div style="{A}"></div><div class=q style="{Q};anchor-scope:all"></div>')
scoped(f'<div style="{A}"></div><div class=q style="{Q};anchor-scope:--x"></div>')
scoped(f'<div class=q style="{Q};anchor-scope:--b;width:50px;height:50px"><div style="{A}"></div></div>')
# The box of the scope as the anchor.
scoped(f'<div style="{SCOPED};{A};margin-left:30px">{q}</div>')
scoped(f'<div style="{SCOPED};{A};margin-left:30px"></div>{q}')
scoped(f'<div style="{SCOPED};{A};position:relative;margin-left:30px">{q}</div>')
scoped(f'<div style="{SCOPED};{AA}">{q}</div>')
# The scope is the containing block, or outside it.
scoped(f'<div style="{SCOPED};position:relative"><div style="{A}"></div>{q}</div>')
scoped(f'<div style="{SCOPED}"><div style="position:relative;margin:1px;height:20px"><div style="{A}"></div>{q}</div></div>')
scoped(f'<div style="{SCOPED}"><div style="{A}"></div><div style="position:relative;margin:1px;height:20px">{q}</div></div>')
# Scopes within scopes: only the nearest one that covers the name counts.
scoped(f'<div style="{SCOPED};height:60px"><div style="{A}"></div><div style="{SCOPED}">{q}</div></div>')
scoped(f'<div style="{SCOPED};height:60px"><div style="{SCOPED}"><div style="{A}"></div></div>{q}</div>')
scoped(f'<div style="{SCOPED};height:60px"><div style="{A}"></div><div style="{SCOPED}"><div style="{A};margin-left:25px"></div>{q}</div></div>')
scoped(f'<div style="{SCOPED};height:60px"><div style="{A}"></div><div style="{SCOPED};anchor-scope:--x"><div style="{A};margin-left:25px"></div>{q}</div></div>')
scoped(f'<div style="{SCOPED};height:60px"><div style="{SCOPED}"><div style="{AA}"></div></div>{q}</div>')
# An inline as the scope; the last anchor in tree order of a scope; out-of-flow and in-flow in one scope.
scoped(f'<span style="anchor-scope:--b"><span style="anchor-name:--b">x</span>{q}</span><span style="anchor-scope:--b"><span style="anchor-name:--b;margin-left:30px">y</span>{q}</span>')
scoped(f'<div style="{SCOPED}"><div style="{A}"></div><div style="{A};margin-left:25px"></div>{q}</div>')
scoped(f'<div style="{SCOPED}"><div style="{A}"></div><div style="{AA}"></div>{q}</div>')
scoped(f'<div style="{SCOPED}"><div style="{AA}"></div><div style="{A}"></div>{q}</div>')
scoped(f'<div style="{SCOPED}"><div style="{A}"></div>{q}<div style="{AA}"></div></div>')
# A later anchor in another scope, or none, does not hide the one that counts.
scoped(f'<div style="{A}"></div><div style="{SCOPED}"><div style="{A};margin-left:25px"></div></div>{q}')
scoped(f'<div style="{SCOPED}"><div style="{AA}"></div>{q}</div><div style="{A};margin-left:25px"></div>')
scoped(f'<div style="{AA}"></div><div style="{SCOPED}"><div style="{A};margin-left:25px"></div>{q}</div>')
# position-anchor and position-area go the same way; a fallback too.
PA = 'position-anchor:--b;'
scoped(f'<div style="{SCOPED}"><div style="{A}"></div><div class=q style="{PA}left:anchor(right,1px);top:anchor(top,2px)"></div></div>', f'<div style="{SCOPED}"><div style="{A};margin-left:25px"></div><div class=q style="{PA}position-area:bottom right"></div></div>')
scoped(f'<div style="{A}"></div><div style="{SCOPED}"><div class=q style="{PA}position-area:bottom right;left:1px;top:2px"></div></div>')
scoped(f'<div style="{SCOPED}"><div style="{A}"></div><div class=q style="{PA}left:anchor(right);top:anchor(bottom);width:anchor-size(width);height:anchor-size(height,7px)"></div></div>')
scoped(f'<div style="{SCOPED}"><div style="{A};margin-left:190px"></div><div class=q style="{PA}left:anchor(right);top:anchor(bottom);width:20px;height:20px;position-try-fallbacks:flip-inline"></div></div>')
# Inside a flex item and a positioned box that is not the containing block.
scoped(f'<div style="display:flex"><div style="{SCOPED}"><div style="{A}"></div>{q}</div><div style="{SCOPED}"><div style="{A};margin-left:5px"></div>{q}</div></div>')
scoped(f'<div style="{SCOPED}"><div style="position:absolute;left:30px;top:40px;width:50px;height:30px;anchor-scope:--x"><div style="{A}"></div></div>{q}</div>')
page("scopes", "", cases)

# Tree-scoped names (CSS Anchor Positioning 1 §2.1): an anchor in a shadow tree is nothing to a box outside it.
SH = lambda body, css="": f'<div><template shadowrootmode=open><style>{css}</style>{body}</template></div>'
cases = []
scoped(SH(f'<div style="{A}"></div>'), q)
scoped(SH(f'<div style="{AA}"></div>'), q)
scoped(f'<div style="{A}"></div>', SH(f'<div style="{A};margin-left:25px"></div>'), q)
scoped(SH(f'<div style="{A};margin-left:25px"></div>'), f'<div style="{A}"></div>', q)
scoped(f'<div style="{A}"></div>', SH(f'<div style="{AA}"></div>'), q)
scoped(SH(f'<div style="{A}"></div>'), SH(f'<div class=q style="position:absolute;background:#f88;width:5px;height:5px;{Q}"></div>'), f'<div class=q style="left:5px;top:5px"></div>')
# Boxes inside shadow trees: the layout JSON has no rectangles for those, tree-scopes.js gets them (positioned_test.cpp compares).
SQ = lambda i, name='--b': f'<div class=sq id=s{i} style="position:absolute;width:5px;height:5px;left:anchor({name} right,1px);top:anchor({name} top,2px)"></div>'
SH2 = lambda body, css="": f'<div class=host><template shadowrootmode=open><style>{css}</style>{body}</template></div>'
scoped(f'<div style="{A}"></div>', SH2(SQ(7)))
scoped(SH2(f'<div style="{A}"></div>' + SQ(8)))
scoped(f'<div style="{A}"></div>', SH2(f'<div style="{A};margin-left:25px"></div>' + SQ(9)))
scoped(SH2(f'<div style="{A};margin-left:25px"></div>' + SQ(10)), f'<div style="{A}"></div>')
scoped(SH2(f'<div style="{A}"></div>'), SH2(SQ(11)))
scoped(f'<div class=host><template shadowrootmode=open><slot></slot>{SQ(12)}</template><div style="{A}"></div></div>')
scoped(SH2(SQ(13), ":host{anchor-name:--b;display:block;height:10px;margin-left:15px}"))
scoped(SH2(SQ(14), ":host{anchor-name:--b;display:block;height:10px;margin-left:15px}"), q)
scoped(SH2(f'<div part=p style="width:10px;height:10px"></div>'), f'<div class=q style="left:anchor(--pt right,1px);top:anchor(--pt top,2px)"></div>')
scoped(SH2(f'<div style="{AA}"></div>' + SQ(16)))
page("tree-scopes", ".host::part(p){anchor-name:--pt}", cases)

# The anchor's box under transforms.
T = 'width:30px;height:20px;background:#8c8;anchor-name:--b;margin-left:20px'
TQ = 'left:anchor(--b right,1px);top:anchor(--b top,2px);width:anchor-size(--b width,3px);height:anchor-size(--b height,4px)'
tq = f'<div class=q style="{TQ}"></div>'
cases = []
for t in ["translateX(10px)", "translate(10px,5px)", "rotate(45deg)", "rotate(45deg) scale(2)", "scale(2)", "rotate(90deg)", "none", "skewX(30deg)", "matrix3d(1,0,0,0,0,1,0,0,0,0,1,0,7,9,0,1)", "perspective(100px) rotateY(30deg)"]:
    scoped(f'<div style="{T};transform:{t}"></div>', tq)
    scoped(f'<div style="{T};transform:{t};position:absolute;top:30px"></div>', tq)
    scoped(f'<div style="margin:5px;height:40px;transform:{t}"><div style="{T}"></div></div>', tq)
# The other transform properties, the origin, relative offsets with them, several levels, 3D and hidden backfaces.
scoped(f'<div style="{T};translate:10px 5px"></div>', tq)
scoped(f'<div style="{T};rotate:45deg"></div>', tq)
scoped(f'<div style="{T};scale:2"></div>', tq)
scoped(f'<div style="{T};transform:rotate(45deg);transform-origin:0 0"></div>', tq)
scoped(f'<div style="{T};transform:scale(2);transform-origin:100% 100%"></div>', tq)
scoped(f'<div style="{T};transform:translateX(10px);position:relative;left:5px"></div>', tq)
scoped(f'<div style="margin:5px;transform:translateX(10px)"><div style="margin:5px;transform:translateY(7px)"><div style="{T};transform:scale(2)"></div></div></div>', tq)
scoped(f'<div style="margin:5px;position:relative;transform:translateX(10px)"><div style="{T};position:absolute;transform:translateY(7px)"></div></div>', tq)
# A transform on the containing block is not part of it, nor on what is outside.
scoped(f'<div style="position:relative;transform:translateX(10px);height:50px"><div style="{T}"></div>{tq}</div>')
scoped(f'<div style="position:relative;transform:rotate(30deg);height:50px"><div style="{T};transform:translateX(10px)"></div>{tq}</div>')
scoped(f'<div style="transform:translateX(10px);height:50px"><div style="{T}"></div>{tq}</div>')
# position-area, anchor-center, fallbacks, and an inline anchor in a transformed block.
scoped(f'<div style="{T};transform:translateX(10px)"></div><div class=q style="position-anchor:--b;position-area:bottom right;width:5px;height:5px"></div>')
scoped(f'<div style="{T};transform:translateX(10px)"></div><div class=q style="position-anchor:--b;justify-self:anchor-center;left:0;top:0;bottom:0;right:0;width:6px;height:6px"></div>')
scoped(f'<div style="{T};transform:translateX(150px)"></div><div class=q style="left:anchor(--b right);top:anchor(--b top);width:50px;height:5px;position-try-fallbacks:flip-inline"></div>')
scoped(f'<div style="margin:5px;transform:translateX(10px)"><span style="anchor-name:--b">x</span></div>{tq}')
scoped(f'<div style="margin:5px;"><span style="anchor-name:--b;display:inline-block;transform:translateX(10px)">x</span></div>{tq}')
# Fixed boxes, each with a name of its own: a fixed box finds the last of a name in the document. (The fixed case in anchor-functions finds another anchor.)
def fixed(i, wrap):
    t = T.replace("--b", f"--f{i}")
    scoped(wrap(t), f'<div class=q style="position:fixed;left:anchor(--f{i} right,1px);top:anchor(--f{i} top,2px);width:anchor-size(--f{i} width,3px);height:anchor-size(--f{i} height,4px)"></div>')
fixed(1, lambda t: f'<div style="{t};transform:translateX(10px)"></div>')
fixed(2, lambda t: f'<div style="{t};transform:rotate(45deg) scale(2)"></div>')
fixed(3, lambda t: f'<div style="margin:5px;height:40px;transform:translateX(10px)"><div style="{t}"></div></div>')
fixed(4, lambda t: f'<div style="margin:5px;height:40px;position:relative;left:9px"><div style="{t};position:absolute;transform:translateX(10px)"></div></div>')
fixed(5, lambda t: f'<div style="{t}"></div>')
page("anchor-transforms", "", cases)

# §5 last successful position option: what a frame ended with goes first in the next layouts, until a property it depends on changes. The script
# moves things two frames in; a forced layout before the first frame is nothing to remember. positioned_test.cpp makes the same changes.
FB = 'left:anchor(--r right);top:anchor(--r bottom);width:60px;height:30px;position-anchor:--r;'
AR = 'position:absolute;anchor-name:--r;width:30px;height:20px;background:#8c8;'
LOW = 'left:60px;top:85px'    # only flip-block fits
MID = 'left:60px;top:40px'    # base and flip-block fit
HIGH = 'left:60px;top:5px'    # only base fits
NONE = 'left:150px;top:40px;width:10px;height:90px'  # neither fits in the block axis nor, with its height, flipped
cases = []
def rem(i, a, q=""):
    cases.append(f'<div class=c style="anchor-scope:--r"><div class=a id=a{i} style="{AR}{a}"></div><div class=q id=q{i} style="{FB}{q}"></div></div>')
rem(1, LOW, "position-try-fallbacks:flip-block")
rem(2, LOW, "position-try-fallbacks:flip-block")
rem(3, LOW, "position-try-fallbacks:flip-block")
rem(4, LOW, "position-try-fallbacks:flip-block")
rem(5, LOW, "position-try-fallbacks:flip-block")
rem(6, LOW, "position-try-fallbacks:flip-inline,flip-block")
rem(7, MID, "position-try-fallbacks:flip-block")
rem(8, LOW, "position-try-fallbacks:flip-block")
rem(9, LOW, "position-try-fallbacks:flip-block")
rem(10, LOW, "position-try-fallbacks:flip-block")
rem(11, LOW, "position-try-fallbacks:flip-block")
rem(12, LOW, "position-try-fallbacks:flip-block")
page("remembered", "", cases)
with open("remembered.html", "a") as f:
    f.write(f"""<script>
const set = (id, v) => document.getElementById(id).style.cssText += ';' + v;
// A forced layout in the first task: nothing of it counts as a frame's.
set('a7', '{LOW}'); document.body.offsetTop; set('a7', '{MID}');
requestAnimationFrame(() => requestAnimationFrame(() => {{
  set('a1', '{MID}');
  set('a2', '{HIGH}');
  set('a3', '{NONE}');
  set('a4', '{MID}'); set('q4', 'position-try-fallbacks:flip-inline,flip-block');
  set('a5', '{MID}'); set('q5', 'left:calc(anchor(--r right) + 1px)');
  set('a6', '{MID}');
  set('a8', '{MID}'); document.body.offsetTop; set('a8', '{HIGH}'); document.body.offsetTop; set('a8', '{MID}');
  set('a9', '{MID}'); set('q9', 'margin-left:1px');
  set('a10', '{MID}'); set('q10', 'position-try-order:most-height');
  set('a11', '{MID}'); set('q11', 'position-area:bottom right;left:auto;top:auto');
  set('a12', '{MID}'); set('q12', 'width:61px;align-self:start');
}}));
</script>
""")
