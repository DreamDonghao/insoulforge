// 固定定位的下拉菜单共用可视区域、翻转及水平边界计算。
export function dropdownPosition(rect: DOMRect, popup: HTMLElement | null,
  {maxListHeight, estimate, threshold, widthLimit}: {
    maxListHeight: number, estimate: number, threshold: number, widthLimit: number
  }) {
  const vw = window.innerWidth
  const vh = window.innerHeight
  const viewport = window.visualViewport
  const visibleTop = viewport?.offsetTop ?? 0
  const visibleBottom = visibleTop + (viewport?.height ?? vh)
  if (rect.bottom < visibleTop || rect.top > visibleBottom || rect.right < 0 || rect.left > vw) {
    return null
  }
  const gap = 6
  const margin = 8
  const spaceBelow = Math.max(0, visibleBottom - rect.bottom - gap - margin)
  const spaceAbove = Math.max(0, rect.top - visibleTop - gap - margin)
  const measuredHeight = popup?.scrollHeight ?? estimate
  const desiredHeight = Math.min(measuredHeight, maxListHeight)

  const placeTop = spaceBelow < Math.min(desiredHeight, threshold) && spaceAbove > spaceBelow
  const availableHeight = Math.min(maxListHeight, Math.floor(placeTop ? spaceAbove : spaceBelow))

  const minWidth = Math.min(rect.width, vw - margin * 2)
  const maxWidth = Math.max(minWidth, Math.min(vw - margin * 2, widthLimit))
  const popupWidth = Math.min(maxWidth, Math.max(minWidth, popup?.offsetWidth ?? minWidth))
  const left = Math.max(margin, Math.min(rect.left, vw - margin - popupWidth))

  const style: Record<string, string> = {
    position: 'fixed',
    left: `${Math.round(left)}px`,
    minWidth: `${Math.round(minWidth)}px`,
    maxWidth: `${Math.round(maxWidth)}px`,
    maxHeight: `${availableHeight}px`
  }
  if (placeTop) {
    style.top = 'auto'
    style.bottom = `${Math.round(vh - rect.top + gap)}px`
  } else {
    style.top = `${Math.round(rect.bottom + gap)}px`
    style.bottom = 'auto'
  }
  return {placeTop, style}
}
