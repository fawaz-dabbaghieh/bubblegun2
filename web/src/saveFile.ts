export function saveFile(content: Blob, fileName: string) {
  const link = document.createElement('a')
  link.href = URL.createObjectURL(content)
  link.download = fileName
  link.click()
  // Once the browser has surely started to save it.
  setTimeout(() => URL.revokeObjectURL(link.href), 60_000)
}
