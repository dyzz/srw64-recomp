// Locale text is emitted at build time. Changing language never requests or replaces artwork.
export function showCardLanguage(face: HTMLElement, language: string) {
  const layers = [...face.querySelectorAll<HTMLElement>('[data-copy]')];
  const selected = layers.find(layer => layer.dataset.copy === language);
  if (!selected) return;
  for (const layer of layers) layer.hidden = layer !== selected;
  face.dataset.language = language;
  const name = selected.dataset.name!;
  face.setAttribute('aria-label', name);
  return { name, tag: selected.lang };
}
