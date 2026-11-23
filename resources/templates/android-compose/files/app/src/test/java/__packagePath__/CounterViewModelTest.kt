package {{package}}

import org.junit.Assert.assertEquals
import org.junit.Test

// Runs on this machine: ./gradlew testDebugUnitTest
class CounterViewModelTest {
    @Test
    fun startsAtZero() {
        assertEquals(0, CounterViewModel().count)
    }

    @Test
    fun incrementAndDecrement() {
        val counter = CounterViewModel()
        counter.increment()
        counter.increment()
        counter.decrement()
        assertEquals(1, counter.count)
    }
}
