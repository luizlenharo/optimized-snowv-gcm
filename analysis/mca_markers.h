/*
 * mca_markers.h — marcadores de região para llvm-mca (e para uica.sh, que
 * reaproveita os mesmos marcadores para extrair a região).
 *
 * Uso:
 *   MCA_BEGIN("nome");  ...corpo...  MCA_END("nome");
 *
 * Só têm efeito com -DMCA_MARKERS (é o que analysis/mca.sh passa). Sem essa
 * macro expandem para nada: asm volatile restringe o escalonador (não é
 * reordenado com outros asm volatile e impede algumas transformações do
 * laço, p.ex. unroll/fusão), então builds normais e de benchmark não podem
 * carregá-los.
 *
 * Onde colocar: em volta do CORPO do laço em regime permanente (o laço de
 * 128/256 bytes por iteração da cifra + GHASH), dentro do for/while — não em
 * volta da função inteira. llvm-mca simula a região repetida N vezes como se
 * fosse um laço; prólogo, epílogo, cauda e redução final do GHASH só poluem
 * o throughput por iteração. Uma região por laço quente; nomes distintos se
 * houver mais de uma (mca.sh -r NOME seleciona uma).
 *
 * Atenção: os marcadores NÃO são barreira para instruções comuns (sem
 * clobber "memory" de propósito, para perturbar o mínimo). O compilador
 * pode subir uma carga para antes do BEGIN ou descer um XOR para depois do
 * END. Confira a região no .s gerado (mca.sh imprime contagem e mnemônicos).
 */
#ifndef MCA_MARKERS_H
#define MCA_MARKERS_H

#ifdef MCA_MARKERS
#define MCA_BEGIN(name) __asm__ volatile("# LLVM-MCA-BEGIN " name)
#define MCA_END(name)   __asm__ volatile("# LLVM-MCA-END " name)
#else
#define MCA_BEGIN(name) do { } while (0)
#define MCA_END(name)   do { } while (0)
#endif

#endif /* MCA_MARKERS_H */
