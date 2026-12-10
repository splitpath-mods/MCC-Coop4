# Dear ImGui vendored copy (pinned)

- Upstream: https://github.com/ocornut/imgui
- Exact revision: tag `v1.91.6` (2014-2024 Omar Cornut and contributors)
- Source archive: https://github.com/ocornut/imgui/archive/refs/tags/v1.91.6.tar.gz
- Archive SHA-256: `c5fbc5dcab1d46064001c3b84d7a88812985cde7e0e9ced03f5677bec1ba502a`
- License: MIT (see LICENSE.txt, copied verbatim from the tag).
- Vendored on 2026-11-15 by the Kit11 implementation task.

Only the files needed for the Kit11 host overlay are vendored: core
(imgui*.cpp/.h, imconfig.h, imstb_*.h) plus the Win32 and DX11 backends.
imgui_demo.cpp and every other directory of the upstream tree (docs, examples,
misc, docking, test engine) are deliberately NOT vendored.

Per-file SHA-256 of the vendored copy:

| File | SHA-256 |
|---|---|
| LICENSE.txt | 0ebf8feb061536bdebd7c6a365b64808ae3479048b1c44113e19037680c5f2be |
| imconfig.h | bd89b32de6a8a286700383bae47b4f4bba753ba13058d1a350770c5232b2e4e8 |
| imgui.cpp | f3b30c055118f045a5f24b2b232ab7fab225f5a32f467a1527849d72c8b5e5c1 |
| imgui.h | bf966c789d320a1072534ec631e12439716664fd4adddc8090f848270cd96999 |
| imgui_draw.cpp | b32739bf7811efca93f724c2965599de0cad79751750941726339207a739f180 |
| imgui_internal.h | 03cc8a978fe9077e8db870ff99357eecc4a7a7f7c57f34df2ed7c29d4a3965bf |
| imgui_tables.cpp | 96e4feab296e7149011740387600e75e470f3b4147306d6563559c0bf2c179bf |
| imgui_widgets.cpp | 258704194865ed4fa6e168763d2ab51bf0cf97f22471965d4550340905f484f4 |
| imstb_rectpack.h | 2efa3d5f7d003c19743b15155dad9f46d9f9fc783a18893d703b431d3c990972 |
| imstb_textedit.h | 77010e494caf72c178b573569612aec409d24380409676325a31d02de0ec64b7 |
| imstb_truetype.h | 87f08919ae8e7223451d0e9d06b62829075d3e920c9e6ad436db9d7e7427ffce |
| backends/imgui_impl_dx11.cpp | cd6ef0a99f4290904f0272f8abfc742a703bd9fa402d66b183112f0960aa6feb |
| backends/imgui_impl_dx11.h | ca2fbee78a100d7853cfe5d76213e1332e6f66b57030893717005f0419305ba6 |
| backends/imgui_impl_win32.cpp | b7c28188bfb6da535aaad5c68f7bc226b30f9a713fbc7d863fe8a8b324b552fb |
| backends/imgui_impl_win32.h | 606df46db972371ac6b5f5ad94bba75a09657da47b259105c4845c1f8638fa0c |

Build flags used by Kit11: `-std=c++17 -O2 -Wall -Wextra` (no `-Werror` on the
vendored sources; Kit11's own sources keep `-Werror`). No imconfig overrides:
the overlay uses the default configuration.
