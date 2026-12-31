/**
 * The length of the root at the start of a path: 1 for "/", 3 for a Windows
 * drive ("C:/"; the server writes Windows paths with "/"), 0 when the path is
 * not absolute.
 */
export function rootLength(path: string): number {
  if (/^[A-Za-z]:\//.test(path)) return 3;
  return path.startsWith("/") ? 1 : 0;
}

/** Match complete path components, including a root ending in a separator. */
export function isInside(path: string, root: string): boolean {
  return path === root || path.startsWith(root.endsWith("/") ? root : root + "/");
}
