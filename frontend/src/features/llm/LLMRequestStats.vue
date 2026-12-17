<script setup lang="ts">
import {computed} from 'vue'
import FieldHelp from '../../components/FieldHelp.vue'
import type {LLMRoleName, ModelSlotStats} from '../../vite-env'

const props = defineProps<{
  role: LLMRoleName
  slot: {index: number, count: number}
  stats?: Record<string, ModelSlotStats>
  clearing: boolean
  aside?: boolean
}>()
const emit = defineEmits<{clear: [index: number | null]}>()

const title = computed(() => props.slot.count > 1 ? `#${props.slot.index + 1} 请求稳定性` : '请求稳定性')
const current = computed(() => props.stats?.[props.slot.index])
const hasOtherStats = computed(() => Object.entries(props.stats ?? {})
  .some(([index, stats]) => Number(index) !== props.slot.index && stats.totalRequests > 0))
const periods = computed(() => {
  const data = current.value
  return [
    {label: '近 24 小时', requests: data?.last24hRequests ?? 0, failures: data?.last24hFailures ?? 0, rate: data?.last24hSuccessRate},
    {label: '累计', requests: data?.totalRequests ?? 0, failures: data?.totalFailures ?? 0, rate: data?.totalSuccessRate}
  ]
})
</script>

<template>
  <section class="stats" :class="{aside}" :aria-label="title" :data-slot="`${role}:${slot.index}`">
    <div class="heading">
      <h2>{{ title }}</h2>
      <FieldHelp :id="`model-${role}-stats-help`" :label="title">
        统计按模型在列表中的位置记录，包含重试请求。更换模型或调整顺序后，历史统计不会随模型移动。清空全部统计会删除当前功能下所有记录，包括已删除模型留下的记录。
      </FieldHelp>
    </div>
    <div class="periods">
      <div v-for="period in periods" :key="period.label" class="period">
        <span class="label">{{ period.label }}</span>
        <span>请求 <strong>{{ period.requests.toLocaleString() }}</strong></span>
        <span>失败 <strong :class="{failures: period.failures > 0}">{{ period.failures.toLocaleString() }}</strong></span>
        <span class="rate"><span :class="{'sr-only': aside}">成功率 </span><strong>{{ period.requests ? period.rate?.toFixed(1) + '%' : '—' }}</strong></span>
      </div>
    </div>
    <div class="actions">
      <button type="button" class="btn btn-secondary btn-sm" :disabled="clearing || !current?.totalRequests"
              @click="emit('clear', slot.index)">
        {{ slot.count > 1 || hasOtherStats ? '清空当前统计' : '清空统计' }}
      </button>
      <button v-if="hasOtherStats" type="button" class="btn btn-secondary btn-sm" :disabled="clearing"
              @click="emit('clear', null)">清空全部统计</button>
    </div>
  </section>
</template>

<style scoped>
.stats, .heading, .periods, .period, .actions {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  min-width: 0;
  gap: 8px;
}
.stats {
  max-width: 960px;
  margin-bottom: 24px;
  padding: 14px 24px;
  gap: 12px 20px;
  background: var(--card-bg);
  border-radius: var(--radius-md);
  color: var(--text-secondary);
  font-size: 13px;
  font-variant-numeric: tabular-nums;
}
.heading { position: relative; gap: 4px; }
h2 { font-size: 14px; font-weight: 600; margin: 0; }
.stats:not(.aside) { position: relative; }
.stats:not(.aside) .heading { position: static; }
.stats:not(.aside) :deep(.help-details) { top: auto; bottom: calc(100% + 6px); }
.periods { flex: 1 1 auto; gap: 8px 24px; }
.period { gap: 6px 14px; overflow-wrap: anywhere; }
.label { font-weight: 600; }
strong { color: var(--text-primary); font-weight: 600; }
.failures { color: var(--danger); }
.aside, .aside .periods, .aside .actions {
  display: grid;
  grid-template-columns: minmax(0, 1fr);
  gap: 10px;
}
.aside { margin: 0; padding: 14px; font-size: 12px; }
.aside h2, .aside .rate { font-size: 13px; }
.aside .period {
  display: grid;
  grid-template-columns: repeat(2, minmax(0, 1fr));
  gap: 4px;
  padding-top: 10px;
  border-top: 1px solid var(--border);
}
.aside .rate { grid-area: 1 / 2; text-align: right; }
.aside .period > span:nth-child(3) { text-align: right; }
.aside .actions { gap: 6px; }
</style>
