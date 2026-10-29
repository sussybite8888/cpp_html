export * from "./b.mjs";
export { a as renamedA } from "./a.mjs";
export * as data from "./data.json" with { type: "json" };
