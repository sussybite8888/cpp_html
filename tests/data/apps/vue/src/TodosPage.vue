<script setup>
import { computed, ref } from 'vue';
const items = ref([]);
const draft = ref('');
const filter = ref('');
let next = 1;
const shown = computed(() => items.value.filter((t) => t.text.includes(filter.value)));
function add() { if (!draft.value) return; items.value.push({ id: next++, text: draft.value }); draft.value = ''; }
function up(t) { const i = items.value.indexOf(t); if (i > 0) items.value.splice(i - 1, 2, items.value[i], items.value[i - 1]); }
function remove(t) { items.value = items.value.filter((x) => x !== t); }
</script>
<template>
  <main id="todos-page">
    <section class="card wide"><h2>Todos</h2>
      <input id="todo-input" type="text" v-model="draft" placeholder="new todo" />
      <button id="todo-add" @click="add">Add</button>
      <input id="todo-filter" type="text" v-model="filter" placeholder="filter" />
      <ul id="todo-list" class="todos">
        <li v-for="t in shown" :key="t.id" :data-text="t.text"><span class="t">{{ t.text }}</span>
          <button class="up" @click="up(t)">Up</button>
          <button class="rm" @click="remove(t)">Remove</button></li>
      </ul></section>
  </main>
</template>
<style scoped>
button { margin: 0 4px; }
</style>
