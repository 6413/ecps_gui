import { defineConfig } from 'vite'
import { svelte } from '@sveltejs/vite-plugin-svelte'

export default defineConfig({
  // relative, so the page also works at /classic/ next to the app's gui
  base: './',
  plugins: [svelte()],
  server: {
    proxy: {
      '/ws': { target: 'ws://127.0.0.1:8080', ws: true }
    }
  }
})
