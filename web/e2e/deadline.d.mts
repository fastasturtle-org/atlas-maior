export const DEFAULT_CHECK_SECONDS: number;
export const CALL_MS: number;
export class DeadlineError extends Error {}
export function withDeadline<T>(promise: Promise<T>, ms: number, describe: string | (() => string)): Promise<T>;
export function parseTimeout(value: string | boolean | undefined, fallback?: number): number;
