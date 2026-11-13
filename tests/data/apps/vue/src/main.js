import { createApp } from 'vue';
import { createRouter, createWebHistory } from 'vue-router';
import App from './App.vue';
import HomePage from './HomePage.vue';
import TodosPage from './TodosPage.vue';
import DataPage from './DataPage.vue';
import './styles.css';

const router = createRouter({
  history: createWebHistory(),
  routes: [
    { path: '/', component: HomePage },
    { path: '/todos', component: TodosPage },
    { path: '/data', component: DataPage },
  ],
});
createApp(App).use(router).mount('#app');
if (location.search.includes('selftest')) import('./selftest.js').then((m) => m.runSelfTest());
