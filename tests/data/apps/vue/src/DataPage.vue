<script setup>
import { defineAsyncComponent, onBeforeUnmount, onMounted, ref } from 'vue';
const LazyChart = defineAsyncComponent(() => import('./LazyChart.vue'));
const out = ref('loading');
const showLazy = ref(false);
const ro = ref('unsupported');
const width = ref(300);
const reveal = ref(typeof IntersectionObserver === 'undefined' ? 'unsupported' : 'waiting');
const roBox = ref(null);
const revEl = ref(null);
let ros, ios;
onMounted(() => {
  fetch('/data/hello.json').then((r) => r.json()).then((d) => { out.value = `${d.message}: ${d.items.join(',')}`; }).catch((e) => { out.value = 'error ' + e; });
  if (typeof ResizeObserver !== 'undefined') {
    ros = new ResizeObserver((es) => { const r = es[0].contentRect; ro.value = `size=${Math.round(r.width + 4)}x${Math.round(r.height + 4)}`; });
    ros.observe(roBox.value);
  }
  if (typeof IntersectionObserver !== 'undefined') {
    ios = new IntersectionObserver((es) => { if (es.some((e) => e.isIntersecting)) reveal.value = 'visible'; });
    ios.observe(revEl.value);
  }
});
onBeforeUnmount(() => { if (ros) ros.disconnect(); if (ios) ios.disconnect(); });
</script>
<template>
  <main id="data-page">
    <section class="card"><h2>Fetch</h2><p id="fetch-out">{{ out }}</p></section>
    <section class="card"><h2>Code splitting</h2>
      <button id="lazy-btn" @click="showLazy = true">Load chart</button>
      <LazyChart v-if="showLazy" /></section>
    <section class="card wide"><h2>ResizeObserver</h2>
      <div id="ro-box" class="robox" ref="roBox" :style="{ width: width + 'px' }"></div>
      <p><span id="ro-out">{{ ro }}</span> <button id="ro-grow" @click="width = 400">Grow</button></p></section>
    <section id="reveal" class="reveal" ref="revEl" :data-state="reveal">Lazily revealed section ({{ reveal }})</section>
  </main>
</template>
<style scoped>
p { margin: 6px 0; }
</style>
