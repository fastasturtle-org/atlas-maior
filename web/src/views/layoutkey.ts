/**
 * The key that a letter or digit shortcut is compared with, in any keyboard
 * layout: the printed Latin letter or digit; else, when the key prints none
 * (Cyrillic `д`, an Option symbol, a dead key), the letter or digit of its
 * physical place; else `key` as it is.
 */
export function shortcutKey(event: Pick<KeyboardEvent, "key" | "code">): string {
  const { key, code } = event;
  if (/^[a-z0-9]$/i.test(key)) return key.toLowerCase();
  // ASCII punctuation on a letter key (Dvorak `;` on KeyZ) is a key of its own.
  const ascii = key.length === 1 && key.charCodeAt(0) < 0x80;
  if (/^Key[A-Z]$/.test(code) && !ascii) return code.slice(3).toLowerCase();
  if (/^Digit[0-9]$/.test(code)) return code.slice(5);
  return key;
}
