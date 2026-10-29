export const url = import.meta.url;
export const resolved = import.meta.resolve("./sub/x.mjs");
export const keys = Object.keys(import.meta).sort().join(",");
