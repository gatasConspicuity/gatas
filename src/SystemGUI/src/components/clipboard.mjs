// Device pages commonly use HTTP, where the modern Clipboard API is unavailable.
export async function copyText(text, clipboard = navigator.clipboard, doc = document) {
  if (!text) throw new Error("Nothing to copy");
  if (clipboard?.writeText) {
    try {
      await clipboard.writeText(text);
      return;
    } catch {
      // Try the browser's legacy copy command, also used on local HTTP pages.
    }
  }

  const field = doc.createElement("textarea");
  field.value = text;
  field.setAttribute("readonly", "");
  field.style.position = "fixed";
  field.style.left = "-9999px";
  let previous = doc.activeElement;
  while (previous?.shadowRoot?.activeElement) previous = previous.shadowRoot.activeElement;
  doc.body.appendChild(field);
  try {
    field.focus();
    field.select();
    field.setSelectionRange(0, text.length);
    if (!doc.execCommand("copy")) throw new Error("Copy unavailable");
  } finally {
    field.remove();
    previous?.focus();
  }
}
