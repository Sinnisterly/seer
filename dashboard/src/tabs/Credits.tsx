// Credits: who made this, where to find more, and the licenses of what it uses.
import creditSvg from "../assets/credit.svg?raw";
import { useStore } from "../lib/store";
import { Icon } from "../ui/Icon";

// Our own logo file, recolored to follow the accent.
const logo = creditSvg
  .replace(/fill="#FE0F24"/gi, 'fill="currentColor"')
  .replace(/<title>[^<]*<\/title>/g, "")
  .replace(/<svg ([^>]*?)width="\d+" height="\d+"/, '<svg $1class="logo" role="img" aria-label="by loathe"');

const libs = [
  { name: "MinHook", license: "BSD 2-Clause", url: "https://github.com/TsudaKageyu/minhook", note: "Default hook backend" },
  { name: "SafetyHook", license: "Boost 1.0", url: "https://github.com/cursey/safetyhook", note: "Optional hook backend" },
  { name: "Zydis", license: "MIT", url: "https://github.com/zyantific/zydis", note: "Disassembly and xref analysis" },
  { name: "Harmony", license: "MIT", url: "https://github.com/pardeike/Harmony", note: "Managed method patches (Unity Mono), with MonoMod, Mono.Cecil and Iced inside" },
  { name: "Dear ImGui", license: "MIT", url: "https://github.com/ocornut/imgui", note: "The in-game menu" },
  { name: "Vulkan headers", license: "MIT", url: "https://github.com/KhronosGroup/Vulkan-Headers", note: "The in-game menu on Vulkan" },
  { name: "nlohmann/json", license: "MIT", url: "https://github.com/nlohmann/json", note: "JSON in the runtime" },
  { name: "React", license: "MIT", url: "https://github.com/facebook/react", note: "This dashboard" },
  { name: "TanStack Virtual", license: "MIT", url: "https://github.com/TanStack/virtual", note: "Large trees and logs" },
];

export function Credits() {
  const { hello } = useStore();
  return (
    <div className="page">
      <div className="credits">
        <div className="card hero">
          <span dangerouslySetInnerHTML={{ __html: logo }} />
          <p className="muted" style={{ position: "relative", margin: "14px 0 0" }}>
            Seer {hello?.sdk ? `v${hello.sdk}` : ""}. One proxy DLL for Unity, Unreal, Godot and native games.
          </p>
        </div>
        <div className="grid2">
          <a className="card link-card" href="https://github.com/Sinnisterly" target="_blank" rel="noreferrer noopener">
            <span className="ic"><Icon name="github" size={20} /></span>
            <span className="grow">
              <strong>GitHub</strong>
              <div className="muted" style={{ fontSize: 12.5 }}>github.com/Sinnisterly. Source, issues and other menus.</div>
            </span>
            <Icon name="chevron" size={16} className="faint" />
          </a>
          <a className="card link-card" href="https://ko-fi.com/loathed" target="_blank" rel="noreferrer noopener">
            <span className="ic"><Icon name="coffee" size={20} /></span>
            <span className="grow">
              <strong>Ko-fi</strong>
              <div className="muted" style={{ fontSize: 12.5 }}>ko-fi.com/loathed. Support the work if it helped you.</div>
            </span>
            <Icon name="chevron" size={16} className="faint" />
          </a>
        </div>
        <div className="card">
          <div className="card-head"><h2 className="grow">License</h2><span className="badge accent">GPL-3.0</span></div>
          <p style={{ margin: 0, padding: 14, fontSize: 13.5, lineHeight: 1.6 }} className="muted">
            This SDK is free software under the GNU General Public License v3.0. If you share a mod built on it, share its source under the same license. Please keep the Seer credit in tools you make with it. It is a request, not a license term, and it is appreciated.
            It is an unofficial tool. It is not made, approved or supported by any game developer or publisher, and every game name and trademark belongs to its owner.
            Use it on single-player and offline games. Do not use it to cheat in online play or to break a game's terms.
          </p>
        </div>
        <div className="card">
          <div className="card-head"><h2 className="grow">Built with</h2></div>
          <table className="table">
            <tbody>
              {libs.map((l) => (
                <tr key={l.name}>
                  <td style={{ fontWeight: 600 }}><a href={l.url} target="_blank" rel="noreferrer noopener" style={{ color: "inherit" }}>{l.name}</a></td>
                  <td className="muted">{l.note}</td>
                  <td style={{ textAlign: "right" }}><span className="badge">{l.license}</span></td>
                </tr>
              ))}
            </tbody>
          </table>
        </div>
        <p className="faint" style={{ textAlign: "center", fontSize: 12, margin: 0 }}>
          <Icon name="heart" size={12} /> made by loathe
        </p>
      </div>
    </div>
  );
}
