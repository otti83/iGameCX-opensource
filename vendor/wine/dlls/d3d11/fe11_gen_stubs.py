#!/usr/bin/env python3

import re
import sys

CHILD = {"QueryInterface", "AddRef", "Release", "GetDevice", "GetPrivateData", "SetPrivateData", "SetPrivateDataInterface"}
RESOURCE = CHILD | {"GetType", "SetEvictionPriority", "GetEvictionPriority", "GetDesc"}
VIEW = CHILD | {"GetResource", "GetDesc"}
STAGES = ("VS", "PS", "GS", "HS", "DS", "CS")

IFACES = [
    ("ID3D11Device", "device", "ID3D11Device",
        {"QueryInterface", "AddRef", "Release", "GetPrivateData", "SetPrivateData", "SetPrivateDataInterface",
         "GetImmediateContext", "GetFeatureLevel", "GetCreationFlags", "GetDeviceRemovedReason",
         "SetExceptionMode", "GetExceptionMode",
         "CreateBuffer", "CreateTexture1D", "CreateTexture2D", "CreateTexture3D", "OpenSharedResource",
         "CreateShaderResourceView", "CreateUnorderedAccessView", "CreateRenderTargetView", "CreateDepthStencilView",
         "CreateInputLayout", "CreateVertexShader", "CreatePixelShader", "CreateGeometryShader",
         "CreateGeometryShaderWithStreamOutput", "CreateHullShader", "CreateDomainShader", "CreateComputeShader",
         "CreateClassLinkage", "CreateBlendState", "CreateDepthStencilState", "CreateRasterizerState",
         "CreateSamplerState", "CreateQuery", "CreatePredicate", "CreateCounter", "CreateDeferredContext",
         "CheckFeatureSupport", "CheckFormatSupport", "CheckMultisampleQualityLevels"}),
    ("ID3D11DeviceContext", "context", "ID3D11DeviceContext",
        CHILD | {stage + method for stage in STAGES for method in
         ("SetShader", "GetShader", "SetShaderResources", "GetShaderResources", "SetSamplers", "GetSamplers",
          "SetConstantBuffers", "GetConstantBuffers")} |
        {"CSSetUnorderedAccessViews", "CSGetUnorderedAccessViews",
         "IASetInputLayout", "IASetVertexBuffers", "IASetIndexBuffer", "IASetPrimitiveTopology",
         "IAGetInputLayout", "IAGetVertexBuffers", "IAGetIndexBuffer", "IAGetPrimitiveTopology",
         "OMSetRenderTargets", "OMSetRenderTargetsAndUnorderedAccessViews", "OMSetBlendState", "OMSetDepthStencilState",
         "OMGetRenderTargets", "OMGetRenderTargetsAndUnorderedAccessViews", "OMGetBlendState", "OMGetDepthStencilState",
         "RSSetState", "RSSetViewports", "RSSetScissorRects", "RSGetState", "RSGetViewports", "RSGetScissorRects",
         "SOSetTargets", "SOGetTargets", "SetPredication", "GetPredication",
         "Draw", "DrawIndexed", "DrawInstanced", "DrawIndexedInstanced", "DrawAuto",
         "DrawInstancedIndirect", "DrawIndexedInstancedIndirect", "Dispatch", "DispatchIndirect",
         "Map", "Unmap", "Begin", "End", "GetData", "CopySubresourceRegion", "CopyResource", "UpdateSubresource",
         "CopyStructureCount", "ResolveSubresource", "GenerateMips",
         "ClearRenderTargetView", "ClearDepthStencilView", "ClearUnorderedAccessViewUint",
         "ClearUnorderedAccessViewFloat", "ClearState", "Flush", "GetType", "GetContextFlags",
         "FinishCommandList", "ExecuteCommandList"}),
    ("ID3D11Texture2D", "texture", "ID3D11Texture2D", RESOURCE),
    ("ID3D11Texture1D", "tex1d", "ID3D11Texture1D", RESOURCE),
    ("ID3D11Texture3D", "tex3d", "ID3D11Texture3D", RESOURCE),
    ("ID3D11Buffer", "buffer", "ID3D11Buffer", RESOURCE),
    ("ID3D11RenderTargetView", "rtv", "ID3D11RenderTargetView", VIEW),
    ("ID3D11ShaderResourceView", "srv", "ID3D11ShaderResourceView", VIEW),
    ("ID3D11DepthStencilView", "dsv", "ID3D11DepthStencilView", VIEW),
    ("ID3D11UnorderedAccessView", "uav", "ID3D11UnorderedAccessView", VIEW),
    ("ID3D11VertexShader", "vs", "ID3D11VertexShader", CHILD),
    ("ID3D11PixelShader", "ps", "ID3D11PixelShader", CHILD),
    ("ID3D11GeometryShader", "gs", "ID3D11GeometryShader", CHILD),
    ("ID3D11HullShader", "hs", "ID3D11HullShader", CHILD),
    ("ID3D11DomainShader", "ds", "ID3D11DomainShader", CHILD),
    ("ID3D11ComputeShader", "cs", "ID3D11ComputeShader", CHILD),
    ("ID3D11InputLayout", "il", "ID3D11InputLayout", CHILD),
    ("ID3D11SamplerState", "sampler", "ID3D11SamplerState", CHILD | {"GetDesc"}),
    ("ID3D11RasterizerState", "rs", "ID3D11RasterizerState", CHILD | {"GetDesc"}),
    ("ID3D11DepthStencilState", "dss", "ID3D11DepthStencilState", CHILD | {"GetDesc"}),
    ("ID3D11BlendState", "bs", "ID3D11BlendState", CHILD | {"GetDesc"}),
    ("ID3D11Query", "query", "ID3D11Query", CHILD | {"GetDataSize", "GetDesc"}),
    ("ID3D11Predicate", "predicate", "ID3D11Predicate", CHILD | {"GetDataSize", "GetDesc"}),
    ("ID3D11CommandList", "cmdlist", "ID3D11CommandList", CHILD | {"GetContextFlags"}),
    ("ID3DDeviceContextState", "ctxstate", "ID3DDeviceContextState", CHILD),
    ("ID3D11Fence", "fence", "ID3D11Fence",
        CHILD | {"CreateSharedHandle", "GetCompletedValue", "SetEventOnCompletion"}),
    ("ID3D11ClassLinkage", "linkage", "ID3D11ClassLinkage", CHILD | {"GetClassInstance", "CreateClassInstance"}),
]

EXTENDS = [
    ("ID3D11Device5", "device5", "ID3D11Device5",
        {"GetImmediateContext1", "GetImmediateContext2", "GetImmediateContext3",
         "CreateDeferredContext1", "CreateDeferredContext2", "CreateDeferredContext3",
         "CreateBlendState1", "CreateRasterizerState1", "CreateRasterizerState2", "CreateDeviceContextState",
         "CheckMultisampleQualityLevels1", "CreateTexture2D1", "CreateTexture3D1", "CreateShaderResourceView1",
         "CreateUnorderedAccessView1", "CreateRenderTargetView1", "CreateQuery1", "CreateFence", "OpenSharedFence", "GetResourceTiling",
         "OpenSharedResource1", "OpenSharedResourceByName"},
        "ID3D11Device", "device"),
    ("ID3D11DeviceContext4", "context4", "ID3D11DeviceContext4",
        {stage + method for stage in STAGES for method in ("SetConstantBuffers1", "GetConstantBuffers1")} |
        {"CopySubresourceRegion1", "UpdateSubresource1", "DiscardResource", "DiscardView", "DiscardView1", "ClearView",
         "SwapDeviceContextState", "IsAnnotationEnabled", "SetMarkerInt", "BeginEventInt", "EndEvent", "Flush1",
         "SetHardwareProtectionState", "GetHardwareProtectionState", "Signal", "Wait"},
        "ID3D11DeviceContext", "context"),
    ("ID3D11BlendState1", "bs1", "ID3D11BlendState1", {"GetDesc1"}, "ID3D11BlendState", "bs"),
    ("ID3D11RasterizerState2", "rs2", "ID3D11RasterizerState2", {"GetDesc1", "GetDesc2"}, "ID3D11RasterizerState", "rs"),
    ("ID3D11Texture2D1", "texture1", "ID3D11Texture2D1", {"GetDesc1"}, "ID3D11Texture2D", "texture"),
    ("ID3D11Texture3D1", "tex3d1", "ID3D11Texture3D1", {"GetDesc1"}, "ID3D11Texture3D", "tex3d"),
    ("ID3D11ShaderResourceView1", "srv1", "ID3D11ShaderResourceView1", {"GetDesc1"}, "ID3D11ShaderResourceView", "srv"),
    ("ID3D11RenderTargetView1", "rtv1", "ID3D11RenderTargetView1", {"GetDesc1"}, "ID3D11RenderTargetView", "rtv"),
    ("ID3D11UnorderedAccessView1", "uav1", "ID3D11UnorderedAccessView1", {"GetDesc1"}, "ID3D11UnorderedAccessView", "uav"),
    ("ID3D11Query1", "query1", "ID3D11Query1", {"GetDesc1"}, "ID3D11Query", "query"),
]

LOCKED = ("ID3D11DeviceContext4", "context4", "ID3D11DeviceContext", "context", CHILD)

ENTRY_RE = re.compile(
    r'([A-Za-z_][A-Za-z0-9_ \t\*]*?)\s*\(STDMETHODCALLTYPE\s*\*([A-Za-z0-9_]+)\)\(',
)


def extract_vtbl(header, vtbl_name):
    start = header.index("typedef struct %s {" % vtbl_name)
    end = header.index("} %s;" % vtbl_name, start)
    return header[start:end]


def parse_methods(block):
    """Yield (ret_type, name, [param_decls]) for each vtbl entry."""
    methods = []
    i = 0
    for m in ENTRY_RE.finditer(block):
        ret = m.group(1).strip()
        name = m.group(2)
        pstart = m.end()
        pend = block.index(");", pstart)
        raw = block[pstart:pend]
        params = [p.strip() for p in raw.split(",")]
        params = [p for p in params if p]
        methods.append((ret, name, params))
    return methods


def param_names_and_decls(params):
    """Return the C parameter declaration string, extracting nothing (widl
    already names each param, e.g. 'ID3D11Device *This')."""
    return ",\n        ".join(params)


OUT_PP = re.compile(r"^(?!.*\bconst\b).*\*\s*\*\s*(\w+)\s*$")


def null_out_params(params):
    """`Type **name` (non-const) is an out-parameter in every D3D11 vtable slot.

    Deliberately conservative: single-pointer out-parameters (UINT *pNum,
    D3D11_..._DESC *pDesc) are NOT touched here, because for those the correct
    value is method-specific -- 0, a memset, or a real answer -- and writing a
    guessed one would be the silently-wrong shape this whole file exists to
    avoid. They are handled per-method or left fail-loud."""
    out = []
    for p in params:
        m = OUT_PP.match(p.strip())
        if m:
            out.append("    if (%s) *%s = NULL;\n" % (m.group(1), m.group(1)))
    return "".join(out)


def fail_return(ret):
    r = ret.replace(" ", "")
    if r == "void":
        return ""              # no return
    if r == "HRESULT":
        return "    return E_NOTIMPL;\n"
    return "    return (%s)0;\n" % ret


SPECIAL = {
    "CheckCounterInfo": ("    if (pCounterInfo) memset(pCounterInfo, 0, sizeof(*pCounterInfo));\n"),
    "CheckCounter":     ("    return E_INVALIDARG;\n"),
}


def gen_iface(header, vtbl_name, tag, iface_type, hand):
    block = extract_vtbl(header, vtbl_name)
    methods = parse_methods(block)
    out = []
    out.append("/* ---- %s (%d methods) ---- */\n" % (vtbl_name, len(methods)))
    out.append(gen_iface_methods(methods, tag, iface_type, hand))
    out.append("\nstatic const %s d11thin_%s_vtbl =\n{\n" % (vtbl_name, tag))
    for _ret, name, _params in methods:
        out.append("    d11thin_%s_%s,\n" % (tag, name))
    out.append("};\n")
    return "".join(out)


def gen_iface_methods(methods, tag, iface_type, hand):
    out = []
    for ret, name, params in methods:
        if name in hand:
            continue
        decl = param_names_and_decls(params)
        nulls = null_out_params(params)
        if name in SPECIAL:
            body = '    FIXME("%%p %s::%s: unimplemented.\\n", This);\n' % (
                iface_type, name)
            tail = SPECIAL[name]
        else:
            body = '    FIXME("%%p %s::%s: unimplemented.\\n", This);\n' % (
                iface_type, name)
            tail = fail_return(ret)
        body = body + nulls
        out.append(
            "static %s STDMETHODCALLTYPE d11thin_%s_%s(\n        %s)\n{\n%s%s}\n" % (
                ret, tag, name, decl, body, tail))
    return "".join(out)


def gen_extended(header, vtbl, tag, iface_type, hand, base_vtbl, base_tag):
    """The base slots point at the base tag's functions (cast: the slot types
    name the extended interface); only the new slots get their own functions."""
    methods = parse_methods(extract_vtbl(header, vtbl + "Vtbl"))
    base = [m[1] for m in parse_methods(extract_vtbl(header, base_vtbl + "Vtbl"))]
    assert [m[1] for m in methods[:len(base)]] == base, vtbl
    new = methods[len(base):]
    stubs = gen_iface_methods(new, tag, iface_type, hand)
    out = ["/* ---- %sVtbl (%d methods, %d new over %s) ---- */\n"
           % (vtbl, len(methods), len(new), base_vtbl), stubs]
    out.append("\nstatic const %sVtbl d11thin_%s_vtbl =\n{\n" % (vtbl, tag))
    for name in base:
        out.append("    (void *)d11thin_%s_%s,\n" % (base_tag, name))
    for _ret, name, _params in new:
        out.append("    d11thin_%s_%s,\n" % (tag, name))
    out.append("};\n")
    return "".join(out)


def gen_locked(header, vtbl, tag, base_vtbl, base_tag, unlocked):
    methods = parse_methods(extract_vtbl(header, vtbl + "Vtbl"))
    base = {m[1] for m in parse_methods(extract_vtbl(header, base_vtbl + "Vtbl"))}
    out = ["/* ---- %sVtbl inside ctx->lock ---- */\n" % vtbl]
    slots = []
    for ret, name, params in methods:
        target = "d11thin_%s_%s" % (base_tag if name in base else tag, name)
        if name in unlocked:
            slots.append("    (void *)%s,\n" % target)
            continue
        args = [re.search(r"(\w+)(?:\[\d*\])?$", p).group(1) for p in params]
        if name in base:
            args[0] = "(%s *)%s" % (base_vtbl, args[0])
        void = ret.replace(" ", "") == "void"
        out.append("static %s STDMETHODCALLTYPE d11thin_locked_%s(\n        %s)\n{\n"
                   "    CRITICAL_SECTION *lock = &impl_from_ID3D11DeviceContext( (ID3D11DeviceContext *)This )->lock;\n"
                   % (ret, name, param_names_and_decls(params)))
        out.append("%s    EnterCriticalSection( lock );\n    %s%s( %s );\n    LeaveCriticalSection( lock );\n%s}\n" % (
            "" if void else "    %s result;\n" % ret, "" if void else "result = ", target, ", ".join(args),
            "" if void else "    return result;\n"))
        slots.append("    d11thin_locked_%s,\n" % name)
    out.append("\nstatic const %sVtbl d11thin_locked_vtbl =\n{\n%s};\n" % (vtbl, "".join(slots)))
    return "".join(out)


def main():
    header = "".join(open(f, encoding="utf-8", errors="replace").read() for f in sys.argv[1:])
    print("/* GENERATED by fe11_gen_stubs.py from wine d3d11.h — do not edit. */")
    print("/* Included by fe11_proxy.c AFTER the hand-written methods. */\n")
    for vtbl_name, tag, iface_type, hand in IFACES:
        print(gen_iface(header, vtbl_name + "Vtbl", tag, iface_type, hand))
    for ext in EXTENDS:
        print(gen_extended(header, *ext))
    print(gen_locked(header, *LOCKED))


if __name__ == "__main__":
    main()
