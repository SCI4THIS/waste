#!/usr/bin/env python3
"""Amalgamate staging source files into a single self-contained HTML.

Takes the index.html template and inlines all external CSS, JS, and data
references to produce a file:// compatible single HTML page.

Usage:
  python3 amalgamate.py --page-dir DIR --tarball-js FILE --loader-js FILE \
      --manifest-tar-xz FILE --xzaux-wasm FILE --output FILE
"""

import argparse
import base64
import sys
from pathlib import Path

_B122_ILLEGAL = (0, 10, 13, 34, 38, 92)
_B122_ILLEGAL_MAP = {val: idx for idx, val in enumerate(_B122_ILLEGAL)}
_B122_SHORTENED = 0b111


def encode_base122(data: bytes) -> str:
    """Encode raw bytes into UTF-8 base-122 compatible with submodules/Base122."""
    n = len(data)
    cur_index = 0
    cur_bit = 0
    out = bytearray()

    def get7():
        nonlocal cur_index, cur_bit
        if cur_index >= n:
            return None
        first_byte = data[cur_index]
        first_part = (((0b11111110 >> cur_bit) & first_byte) << cur_bit) & 0xFF
        first_part >>= 1
        cur_bit += 7
        if cur_bit < 8:
            return first_part
        cur_bit -= 8
        cur_index += 1
        if cur_index >= n:
            return first_part
        second_byte = data[cur_index]
        second_part = (0xFF00 >> cur_bit) & second_byte & 0xFF
        second_part >>= 8 - cur_bit
        return first_part | second_part

    while True:
        bits = get7()
        if bits is None:
            break
        illegal_index = _B122_ILLEGAL_MAP.get(bits, -1)
        if illegal_index != -1:
            next_bits = get7()
            b1 = 0b11000010
            b2 = 0b10000000
            if next_bits is None:
                b1 |= (_B122_SHORTENED & 0b111) << 2
                next_bits = bits
            else:
                b1 |= (illegal_index & 0b111) << 2
            if next_bits & 0b01000000:
                b1 |= 1
            b2 |= next_bits & 0b00111111
            out.append(b1)
            out.append(b2)
        else:
            out.append(bits)

    return out.decode("utf-8")


def main() -> int:
    parser = argparse.ArgumentParser(description="Amalgamate HTML page")
    parser.add_argument("--page-dir", type=Path, required=True,
                        help="Authored frontend directory")
    parser.add_argument("--tarball-js", type=Path, required=True,
                        help="Path to tarball.js")
    parser.add_argument("--loader-js", type=Path, required=True,
                        help="Path to loader.js")
    parser.add_argument("--manifest-tar-xz", type=Path, required=True,
                        help="Path to compressed manifest.tar.xz")
    parser.add_argument("--xzaux-wasm", type=Path, required=True,
                        help="Path to xzaux.wasm")
    parser.add_argument("--output", type=Path, required=True,
                        help="Output HTML file")
    parser.add_argument("--chunk-size", type=int, default=1048576,
                        help="Chunk size for payload splitting (default: 1MB)")
    args = parser.parse_args()

    if args.chunk_size <= 0:
        parser.error("--chunk-size must be positive")

    page_dir = args.page_dir
    index_html = page_dir / "index.html"
    style_css = page_dir / "style.css"
    app_js = page_dir / "app.js"
    terminal_dir = page_dir / "terminal"
    terminal_model_js = terminal_dir / "model.js"
    terminal_glf_js = terminal_dir / "glf.js"
    terminal_renderer_js = terminal_dir / "renderer.js"
    terminal_render_test_js = terminal_dir / "render-test.js"
    test_suite_js = page_dir / "test-suite.js"

    sources = [index_html, style_css, app_js, args.tarball_js, args.loader_js,
               args.manifest_tar_xz, args.xzaux_wasm, terminal_model_js,
               terminal_glf_js, terminal_renderer_js, terminal_render_test_js, test_suite_js]
    for f in sources:
        if not f.is_file():
            print(f"error: required file not found: {f}", file=sys.stderr)
            return 1

    html = index_html.read_text(encoding="utf-8")

    def inline(tag: str, source: str, replacement: str = "script") -> None:
        nonlocal html
        if html.count(tag) != 1:
            raise ValueError(f"expected one {tag} in {index_html}")
        html = html.replace(tag, f"<{replacement}>\n{source}\n</{replacement}>")

    # 1. The Bash theme is installed in /root/app and is loaded after the
    # compressed VFS is unpacked. The index keeps only loading-overlay CSS.
    html = html.replace(f'<link rel="stylesheet" href="{style_css.name}">', "")

    # 2. Inline tarball.js
    tarball_js = args.tarball_js.read_text(encoding="utf-8")
    inline('<script src="tarball.js"></script>', tarball_js)

    # 3. Inline loader.js
    loader_js = args.loader_js.read_text(encoding="utf-8")
    inline('<script src="loader.js"></script>', loader_js)

    # 4. The Bash runtime executes from the extracted package, not from HTML.
    inline(f'<script src="{app_js.name}"></script>', "")
    inline('<script src="test-suite.js"></script>', "")
    inline('<script src="terminal/render-test.js"></script>', "")
    inline('<script src="../../../build/html-rt/runtime-config.js"></script>', "")

    # 4b. Inline the terminal model and renderer.  These are intentionally
    # separate source files for Node fixtures, but the final page must remain
    # a single file:// document.
    for source_path, tag in [
            (terminal_model_js, '<script src="terminal/model.js"></script>'),
            (terminal_glf_js, '<script src="terminal/glf.js"></script>'),
            (terminal_renderer_js, '<script src="terminal/renderer.js"></script>')]:
        inline(tag, "")

    # 5. Keep the styled loading markup before the payload, and expose progress
    # after each complete chunk as the HTML arrives. Painting is scheduled by
    # the browser; separate inline scripts do not force a paint between chunks.
    tar_data = args.manifest_tar_xz.read_bytes()
    chunk_size = args.chunk_size
    chunks = []
    for i in range(0, len(tar_data), chunk_size):
        chunks.append(encode_base122(tar_data[i:i + chunk_size]))
    total = len(chunks)

    xzaux_data = args.xzaux_wasm.read_bytes()
    xzaux_b64 = base64.b64encode(xzaux_data).decode("ascii")

    progressive = []
    progressive.append(
        '<script>window.MANIFEST_URLS=[];'
        'window.__wasteSetLoad=function(m){'
        'var s=document.getElementById("loading-status");'
        'if(s)s.textContent=m;'
        '};'
        f'__wasteSetLoad("Loading application (0 of {total} chunks)\u2026");'
        '</script>'
    )
    for i, b122 in enumerate(chunks):
        progressive.append(f'<span hidden data-b122="{b122}"></span>')
        progressive.append(
            f'<script>__wasteSetLoad("Loading application ({i + 1} of {total} chunks)\u2026");</script>'
        )
    progressive.append(
        f'<script>var XZAUX_URL="data:application/wasm;base64,{xzaux_b64}";</script>'
    )

    original_block = (
        '  <script>\n'
        '  var MANIFEST_URLS = [\n'
        '"manifest.tar.xz"\n'
        '  ];\n'
        '  var XZAUX_URL =\n'
        '"xzaux.wasm.b64"\n'
        '  ;\n'
        '  </script>'
    )
    if html.count(original_block) != 1:
        raise ValueError(f"expected manifest/xz block in {index_html}")
    html = html.replace(original_block, "\n".join(progressive))
    print(f"  Manifest: {len(tar_data):,} bytes -> {total} base122 chunk(s)")
    print(f"  xzaux.wasm: {len(xzaux_data):,} bytes ({len(xzaux_b64):,} chars base64)")

    # 7. Flip is_staging to false
    html = html.replace("is_staging: true", "is_staging: false")

    if '<script src=' in html or '<link rel="stylesheet"' in html:
        raise ValueError("offline page still contains external script/style references")

    # Write output
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(html, encoding="utf-8")
    print(f"  Output: {args.output} ({args.output.stat().st_size:,} bytes)")

    return 0


if __name__ == "__main__":
    sys.exit(main())
