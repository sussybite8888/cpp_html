<template>
  <header class="site"><h1>Vue test app</h1>
    <nav>
      <RouterLink to="/" data-nav="home">Home</RouterLink>
      <RouterLink to="/todos" data-nav="todos">Todos</RouterLink>
      <RouterLink to="/data" data-nav="data">Data</RouterLink>
    </nav></header>
  <RouterView />
</template>
