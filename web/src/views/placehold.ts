/**
 * A click on the selected row of the index clears the selection at once, but
 * the place block keeps what it shows for the time of a double click: a
 * second click enters the folder, with no other content in between.
 */
let until = 0;

export function holdPlace(ms: number, now = Date.now()): void {
  until = now + ms;
}

/** The time left of the hold, 0 when there is none. */
export function placeHoldLeft(now = Date.now()): number {
  return Math.max(0, until - now);
}

export function releasePlace(): void {
  until = 0;
}
