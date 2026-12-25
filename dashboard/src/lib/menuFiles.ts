// The pictures and fonts a menu uses: loading them for the preview and adding new ones.
import { useEffect, useState } from "react";
import type { MenuLook } from "../protocol";
import { useStore } from "./store";

// A request holds 1 MB, and base64 adds a third.
const PART = 600 * 1024;
// The longest side of each kind of picture.
export const PICTURE = { bg: 1024, logo: 256, icon: 64 };

export const mimeOf = (name: string) =>
  /\.png$/i.test(name) ? "image/png" : /\.jpe?g$/i.test(name) ? "image/jpeg" : /\.otf$/i.test(name) ? "font/otf" : "font/ttf";

// The runtime only takes plain names: letters, numbers, spaces, dots, dashes and underscores.
export function plainName(name: string, ext: string, prefix = "") {
  const stem = name.replace(/\.[^.]*$/, "").normalize("NFKD").replace(/[\u0300-\u036f]/g, "")
    .replace(/[^A-Za-z0-9 _.-]+/g, "_").replace(/\.{2,}/g, ".").replace(/^[ ._]+|[ ._]+$/g, "");
  return `${prefix}${stem || "file"}`.slice(0, 70) + `.${ext}`;
}

export function toBase64(bytes: Uint8Array) {
  let s = "";
  for (let i = 0; i < bytes.length; i += 0x8000) s += String.fromCharCode(...bytes.subarray(i, i + 0x8000));
  return btoa(s);
}

async function resized(file: File, side: number) {
  const img = await createImageBitmap(file).catch(() => { throw new Error("That is not a picture the browser can read. Use a PNG or JPG."); });
  const scale = Math.min(1, side / Math.max(img.width, img.height));
  const canvas = document.createElement("canvas");
  canvas.width = Math.max(1, Math.round(img.width * scale));
  canvas.height = Math.max(1, Math.round(img.height * scale));
  canvas.getContext("2d")!.drawImage(img, 0, 0, canvas.width, canvas.height);
  img.close();
  const type = file.type === "image/jpeg" ? "image/jpeg" : "image/png";
  const blob = await new Promise<Blob | null>((done) => canvas.toBlob(done, type, 0.9));
  if (!blob) throw new Error("Could not resize that picture. Try another one.");
  return { blob, ext: type === "image/jpeg" ? "jpg" : "png" };
}

type Request = <T>(op: string, args?: Record<string, unknown>) => Promise<T>;

export async function sendFile(request: Request, name: string, bytes: Uint8Array) {
  const parts = Math.max(1, Math.ceil(bytes.length / PART));
  for (let part = 0; part < parts; part++)
    await request("menu.file.add", { name, data: toBase64(bytes.subarray(part * PART, (part + 1) * PART)), part, parts });
}

// Adds a picture (resized for its use) or a font, and returns the name it was saved under.
export async function addFile(request: Request, file: File, use: keyof typeof PICTURE | "font"): Promise<string> {
  let blob: Blob = file, name: string;
  if (use === "font") {
    const ext = /\.(ttf|otf)$/i.exec(file.name)?.[1].toLowerCase();
    if (!ext) throw new Error("Pick a .ttf or .otf font file.");
    name = plainName(file.name, ext);
  } else {
    const out = await resized(file, PICTURE[use]);
    blob = out.blob;
    name = plainName(file.name, out.ext, `${use}-`);
  }
  if (blob.size > 8 * 1024 * 1024) throw new Error("That file is over 8 MB. Use a smaller one.");
  await sendFile(request, name, new Uint8Array(await blob.arrayBuffer()));
  return name;
}

export function usedFiles(look: MenuLook | undefined, tabs: { icon?: string }[]): string[] {
  const names = tabs.map((t) => (t.icon?.startsWith("file:") ? t.icon.slice(5) : ""));
  if (look) names.push(look.logo, look.background.kind === "image" ? look.background.image : "", look.font.kind === "file" ? look.font.name : "");
  return [...new Set(names.filter(Boolean))].sort();
}

// name -> data URL, which the page's security policy allows. Change `version` when a file was replaced.
export function useMenuFiles(names: string[], version = 0): Record<string, string> {
  const { t } = useStore();
  const [files, setFiles] = useState<Record<string, string>>({});
  const list = JSON.stringify(names);
  useEffect(() => {
    let stale = false;
    Promise.all((JSON.parse(list) as string[]).map((name) =>
      t.request<{ data: string }>("menu.file.get", { name }).then((r) => [name, `data:${mimeOf(name)};base64,${r.data}`], () => null),
    )).then((all) => { if (!stale) setFiles(Object.fromEntries(all.filter((x) => x !== null))); });
    return () => { stale = true; };
  }, [t, list, version]);
  return files;
}
