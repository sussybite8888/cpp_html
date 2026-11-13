<script setup>
import { nextTick, onMounted, ref } from 'vue';
const count = ref(0);
const text = ref('');
const log = ref([]);
const measure = ref('');
const box = ref(null);
onMounted(async () => {
  log.value.push('mounted');
  Promise.resolve().then(() => log.value.push('micro'));
  setTimeout(() => log.value.push('timeout'), 20);
  requestAnimationFrame(() => log.value.push('raf'));
  await nextTick();
  const r = box.value.getBoundingClientRect();
  measure.value = `w=${r.width} h=${r.height}`;
});
</script>
<template>
  <main id="home-page">
    <div class="strip">
      <button id="counter" @click="count++">Clicks: <b id="count-val">{{ count }}</b></button>
      <input id="text" type="text" v-model="text" placeholder="type here" />
    </div>
    <section class="card"><h2>Counter</h2><p>Count is <b>{{ count }}</b> (button is in the fixed strip).</p></section>
    <section class="card"><h2>v-model input</h2>
      <p>You typed: <span id="echo">{{ text }}</span> (<span id="echo-len">{{ text.length }}</span> chars)</p></section>
    <section class="card"><h2>Effects</h2><p id="effects-log">{{ log.join(',') }}</p></section>
    <section class="card"><h2>Layout</h2>
      <div id="measure-box" class="measure" ref="box"></div><p id="measure-out">{{ measure }}</p></section>
    <Teleport to="#portal-root"><div id="portal-content" class="portal">Portal says hi</div></Teleport>
  </main>
</template>
<style scoped>
section.card p { margin: 4px 0; }
</style>
