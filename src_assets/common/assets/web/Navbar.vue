<template>
  <nav class="z-nav" aria-label="Main">
    <a class="z-brand" href="./">
      <img src="/images/logo-apollo-45.png" width="30" height="30" alt="">
      <span>ZeroApollo</span>
    </a>
    <a v-for="item in items" :key="item.path" class="z-link" :href="'.' + item.path"
       :class="{ active: item.path === current }" :aria-current="item.path === current ? 'page' : null">
      <i class="fas fa-fw" :class="item.icon" aria-hidden="true"></i>
      <span>{{ $t('navbar.' + item.label) }}</span>
    </a>
  </nav>
</template>

<script setup>
const items = [
  { path: '/', icon: 'fa-house', label: 'home' },
  { path: '/pin', icon: 'fa-tablet-screen-button', label: 'pin' },
  { path: '/apps', icon: 'fa-gamepad', label: 'applications' },
  { path: '/config', icon: 'fa-sliders', label: 'configuration' },
  { path: '/password', icon: 'fa-key', label: 'password' },
  { path: '/troubleshooting', icon: 'fa-wrench', label: 'troubleshoot' },
]
const current = location.pathname.replace(/(.)\/$/, '$1')
</script>
