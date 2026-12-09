#pragma once
#include <dwrite.h>
#include <wrl/client.h>
#include <string>

// AI 生成辅助歌词的行首标识：以对象替换字符占位，绑定为 DirectWrite 内联对象。
// 星形通过文字渲染器的 DrawGlyphRun 输出，因此沿用当前文字画刷、描边、光晕和不透明度。
namespace ai_marker {

inline constexpr wchar_t kPlaceholder = 0xFFFC;

Microsoft::WRL::ComPtr<IDWriteInlineObject> create(IDWriteFactory* factory, float fontSize);
// text 以占位符开头时把首字符绑定为标识；layout 必须由 text 创建。
void bind(IDWriteTextLayout* layout, const std::wstring& text, IDWriteInlineObject* marker);

} // namespace ai_marker
