//! Bounded FIFO for pending Media Foundation sample requests.
use std::collections::VecDeque;

pub struct TokenQueue<T> {
    items: VecDeque<T>,
    capacity: usize,
    overflow: u64,
    high_water: usize,
}

impl<T> TokenQueue<T> {
    pub fn new(capacity: usize) -> Self {
        let capacity = capacity.max(1);
        Self {
            items: VecDeque::with_capacity(capacity),
            capacity,
            overflow: 0,
            high_water: 0,
        }
    }

    pub fn push(&mut self, token: T) -> Result<(), T> {
        if self.items.len() == self.capacity {
            self.overflow = self.overflow.saturating_add(1);
            return Err(token);
        }
        self.items.push_back(token);
        self.high_water = self.high_water.max(self.items.len());
        Ok(())
    }

    pub fn pop(&mut self) -> Option<T> {
        self.items.pop_front()
    }
    pub fn clear(&mut self) {
        self.items.clear();
    }
    pub fn len(&self) -> usize {
        self.items.len()
    }
    pub fn is_empty(&self) -> bool {
        self.items.is_empty()
    }
    pub fn capacity(&self) -> usize {
        self.capacity
    }
    pub fn overflow(&self) -> u64 {
        self.overflow
    }
    pub fn high_water(&self) -> usize {
        self.high_water
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn bounded_fifo_retains_rejected_token_and_statistics() {
        let mut queue = TokenQueue::new(2);
        assert_eq!(queue.push(10), Ok(()));
        assert_eq!(queue.push(20), Ok(()));
        assert_eq!(queue.push(30), Err(30));
        assert_eq!(queue.pop(), Some(10));
        assert_eq!(queue.pop(), Some(20));
        assert!(queue.is_empty());
        assert_eq!(
            (queue.capacity(), queue.overflow(), queue.high_water()),
            (2, 1, 2)
        );
        queue.push(40).unwrap();
        queue.clear();
        assert_eq!(queue.len(), 0);
    }
}
